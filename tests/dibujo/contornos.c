/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los rellenos con muchísimos contornos (Kripta Studios). Todos los paths, salvo los pequeños de 4 y 5,
 * pasan del umbral de coste de kripta_relleno_rejilla.inc: con LADO px de alto, la media de aristas activas por fila
 * pasa de 8192.
 *
 * 1. El mismo dibujo escrito de formas equivalentes según ISO 32000 (8.5.3.3, regla no nula) tiene que dar los
 *    mismos píxeles. Son NAGUJAS triángulos finos que cruzan la página, detrás de un triángulo grueso fuera de
 *    ella, del mismo sentido:
 *     - separado: un subpath por aguja (A B C h);
 *     - unido: las agujas en grupos dentro de un subpath, de la A de una a la A de la siguiente y, al final, de
 *       vuelta por las mismas A (tramos de ida y vuelta, que no cambian el número de vueltas), con algunos lados
 *       escritos como Bézier rectas (c, v e y con los controles en los extremos);
 *     - girado: un subpath por aguja, pero cada una desde otro de sus vértices y en el otro sentido (todas, y el
 *       triángulo grueso también: con la regla no nula pintan lo mismo).
 *    Las tres páginas, idénticas byte a byte, con 1 y con 8 hilos, y pintando algo.
 * 2. Piezas contiguas: un disco en abanico de NABANICO triángulos finos que comparten lados es una sola región y
 *    sale opaco por dentro (como capas independientes saldría al 63 %), escriba el path los triángulos en un
 *    orden o en el contrario (byte a byte), con 1 y con 8 hilos.
 * 3. Gruesos: NRECT copias del mismo polígono de 32,5 px de ancho dejan la columna 32 a medio cubrir, como una
 *    sola (como capas independientes saldría opaca).
 * 4. Finos que no se solapan al azar: la cobertura es la del path entero, no la de sus contornos como capas
 *    independientes. Cada dibujo, con MUCHOS contornos y con POCOS (por debajo del umbral), y con 1 y 8 hilos:
 *     - tiras inclinadas de 1,3 veces su paso, que se solapan un poco sin lados comunes: macizo (como capas, 73 %);
 *     - la misma tira fina repetida: lo que cubre una (como capas, opaca);
 *     - un abanico de agujas que ocupan 0,7 de su paso, sin tocarse: 70 % (como capas, 50 %).
 * 5. Tiras paralelas a los ejes repetidas y parcialmente superpuestas.
 * Sale con 0 si todo va bien. */
#include <math.h>

#include "prueba.h"

enum { LADO = 64, NAGUJAS = 12000, GRUPO = 700, NABANICO = 20000, NRECT = 4200, MUCHOS = 6000, POCOS = 60 };

/* Vértices de la aguja i: base A y C junto al ángulo t del círculo, punta B en el ángulo 7t. */
static void aguja(int i, double v[3][2]) {
    const double t = (i + 0.5) * 2.0 * 3.141592653589793 / NAGUJAS, R = 48.0, C = 50.0, ancho = 0.004;
    double ax = R * cos(t), ay = R * sin(t), bx = R * cos(7.0 * t), by = R * sin(7.0 * t);
    double dx = bx - ax, dy = by - ay, l = hypot(dx, dy);
    if (l < 1e-9) l = 1e-9;
    double nx = -dy / l * ancho, ny = dx / l * ancho;
    v[0][0] = C + ax - nx; v[0][1] = C + ay - ny;
    v[1][0] = C + bx;      v[1][1] = C + by;
    v[2][0] = C + ax + nx; v[2][1] = C + ay + ny;
}

/* El lado de p a q: casi siempre l; uno de cada diez, una Bézier recta. */
static void lado(texto *t, const double p[2], const double q[2], unsigned *azar) {
    *azar = *azar * 1103515245u + 12345u;
    switch ((*azar >> 16) % 30u) {
    case 0: poner(t, "%.4f %.4f %.4f %.4f %.4f %.4f c\n", p[0], p[1], q[0], q[1], q[0], q[1]); break;
    case 1: poner(t, "%.4f %.4f %.4f %.4f v\n", q[0], q[1], q[0], q[1]); break;
    case 2: poner(t, "%.4f %.4f %.4f %.4f y\n", p[0], p[1], q[0], q[1]); break;
    default: poner(t, "%.4f %.4f l\n", q[0], q[1]); break;
    }
}

enum { SEPARADO, UNIDO, GIRADO };

static void contenido(texto *t, int forma) {
    double v[3][2];
    aguja(0, v);
    double area = (v[1][0] - v[0][0]) * (v[2][1] - v[0][1]) - (v[2][0] - v[0][0]) * (v[1][1] - v[0][1]);
    if (forma == GIRADO) area = -area;
    poner(t, "0.1 0.1 0.35 rg\n");
    if (area > 0) poner(t, "10 200 m 90 200 l 50 300 l h\n");
    else poner(t, "50 300 m 90 200 l 10 200 l h\n");
    unsigned azar = 7u;
    for (int g = 0; g < NAGUJAS; g += GRUPO) {
        int fin = g + GRUPO < NAGUJAS ? g + GRUPO : NAGUJAS;
        for (int i = g; i < fin; i++) {
            aguja(i, v);
            if (forma == SEPARADO) {
                poner(t, "%.4f %.4f m %.4f %.4f l %.4f %.4f l h\n", v[0][0], v[0][1], v[1][0], v[1][1], v[2][0], v[2][1]);
                continue;
            }
            if (forma == GIRADO) {
                const int k = i % 3;
                poner(t, "%.4f %.4f m %.4f %.4f l %.4f %.4f l h\n", v[k][0], v[k][1], v[(k + 2) % 3][0],
                      v[(k + 2) % 3][1], v[(k + 1) % 3][0], v[(k + 1) % 3][1]);
                continue;
            }
            poner(t, "%.4f %.4f %s\n", v[0][0], v[0][1], i == g ? "m" : "l");
            for (int q = 0; q < 3; q++) lado(t, v[q], v[(q + 1) % 3], &azar);
        }
        if (forma == UNIDO) {
            for (int i = fin - 2; i >= g; i--) {
                aguja(i, v);
                poner(t, "%.4f %.4f l\n", v[0][0], v[0][1]);
            }
            poner(t, "h\n");
        }
    }
    poner(t, "f\n");
}

/* Abanico de centro (32,3; 31,7) y radio 30, del primer triángulo al último o al revés. */
static void abanico(texto *t, bool al_reves) {
    poner(t, "0 g\n");
    for (int k = 0; k < NABANICO; k++) {
        const int i = al_reves ? NABANICO - 1 - k : k;
        const double a0 = i * 2.0 * 3.141592653589793 / NABANICO, a1 = (i + 1) * 2.0 * 3.141592653589793 / NABANICO;
        poner(t, "32.3 31.7 m %.5f %.5f l %.5f %.5f l h\n", 32.3 + 30.0 * cos(a0), 31.7 + 30.0 * sin(a0),
              32.3 + 30.0 * cos(a1), 31.7 + 30.0 * sin(a1));
    }
    poner(t, "f\n");
}

/* NRECT veces el mismo pentágono: el rectángulo [0, 32,5] x [0, 64] con un vértice más fuera de la página, a la
 * izquierda (un rectángulo de 4 vértices iría por la ruta de rectángulos y no por la de paths). */
static void gruesos(texto *t) {
    poner(t, "0 g\n");
    for (int k = 0; k < NRECT; k++) poner(t, "0 0 m 32.5 0 l 32.5 64 l 0 64 l -10 32 l h\n");
    poner(t, "f\n");
}

/* n tiras de lado a lado de la página que avanzan 5 px de abajo arriba, cada una de 1,3 veces el paso: cubren entera la
 * banda de ANCHO_TIRAS px que empieza en x = 4 (abajo). */
enum { ANCHO_TIRAS = 48 };
static void tiras(texto *t, int n) {
    const double paso = (double)ANCHO_TIRAS / n;
    poner(t, "0 g\n");
    for (int i = 0; i < n; i++) {
        const double x = 4.0 + i * paso;
        poner(t, "%.5f -1 m %.5f -1 l %.5f 65 l %.5f 65 l h\n", x, x + 1.3 * paso, x + 5.0 + 1.3 * paso, x + 5.0);
    }
    poner(t, "f\n");
}

/* n veces la misma tira de 0,1 px de ancho dentro de la columna 20 (con una punta fuera de la página, para que no sea un
 * rectángulo). */
static void copias(texto *t, int n) {
    poner(t, "0 g\n");
    for (int i = 0; i < n; i++) poner(t, "20.3 -1 m 20.35 -2 l 20.4 -1 l 20.4 65 l 20.3 65 l h\n");
    poner(t, "f\n");
}

/* n agujas desde (32, -40), 40 px por debajo de la página, hasta y = 66, entre x = 0 y x = 64 a esa altura; cada una ocupa
 * 0,7 de su paso. */
static void rayos(texto *t, int n) {
    const double paso = 64.0 / n;
    poner(t, "0 g\n");
    for (int i = 0; i < n; i++)
        poner(t, "32 -40 m %.5f 66 l %.5f 66 l h\n", (i + 0.7) * paso, i * paso);
    poner(t, "f\n");
}

/* El PDF de una página de lado_pt x lado_pt con el contenido c. */
static pdf pdf_de(const texto *c, int lado_pt) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R >>", lado_pt, lado_pt);
    pdf_contenido(&p, c->b);
    pdf_acabar(&p);
    return p;
}

static pdf pdf_agujas(int forma) {
    texto c = {0};
    contenido(&c, forma);
    pdf p = pdf_de(&c, 100);
    free(c.b);
    return p;
}

static void pintar(const pdf *p, int hilos, uint8_t *px) {
    bp_doc *d = pdf_abrir(p);
    dibujar(d, 0, LADO, LADO, hilos, px);
    bp_close(d);
}

/* Cobertura (0 a 1) del píxel (x, y), con y desde arriba, de un dibujo negro sobre blanco. */
static double cobertura(const uint8_t *px, int x, int y) { return 1.0 - px[(y * LADO + x) * 4] / 255.0; }

static void ordenados(int n) {
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4];
    void (*const dibujo[3])(texto *, int) = {tiras, copias, rayos};
    for (int k = 0; k < 3; k++) {
        texto c = {0};
        dibujo[k](&c, n);
        pdf t = pdf_de(&c, LADO);
        pintar(&t, 8, a);
        pintar(&t, 1, b);
        COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "%d finos ordenados, dibujo %d: otra imagen con 1 y con 8 hilos", n, k);
        free(c.b);
        pdf_liberar(&t);
        double suma = 0.0, menor = 1.0, mayor = 0.0;
        int cuenta = 0;
        for (int y = 0; y < LADO; y++) {
            /* columnas de dentro: la banda de las tiras, la columna 20, o el abanico (con 2 px de margen) */
            const double alto = LADO - y - 0.5, medio = 32.0 * (alto + 40.0) / 106.0;
            int x0 = 20, x1 = 21;
            if (dibujo[k] == tiras) { x0 = 11; x1 = ANCHO_TIRAS + 3; }
            if (dibujo[k] == rayos) { x0 = (int)(34.0 - medio); x1 = (int)(30.0 + medio); }
            for (int x = x0; x < x1; x++, cuenta++) {
                const double v = cobertura(a, x, y);
                suma += v;
                menor = v < menor ? v : menor;
                mayor = v > mayor ? v : mayor;
            }
        }
        const double media = suma / cuenta;
        if (dibujo[k] == tiras) COMPROBAR(menor >= 0.98, "%d tiras que se solapan no salen macizas (%.3f)", n, menor);
        if (dibujo[k] == copias)
            COMPROBAR(menor >= 0.09 && mayor <= 0.11, "%d copias no cubren como una, 0,1 (%.3f a %.3f)", n, menor, mayor);
        if (dibujo[k] == rayos) COMPROBAR(fabs(media - 0.7) <= 0.02, "%d agujas sin solape no cubren 0,7 (%.3f)", n, media);
    }
}

/* Mismo alcance en un eje. Las copias no contiguas y el solape parcial
 * deben dar el mismo gris que una tira de la anchura de la unión. */
static void tiras_de_ejes(void) {
    texto t = {0};
    poner(&t, "0 g 2 3 60 .5 re 2 8 60 .375 re 2 3 60 .5 re 2 8.25 60 .25 re f\n");
    poner(&t, "4 12 m 4.5 12 l 4.5 62 l 4 62 l h 4 12 m 4.5 12 l 4.5 62 l 4 62 l h F\n");
    poner(&t, "7 12 .5 50 re 7 12 .5 50 re f*\n");
    poner(&t, "11 12 .5 50 re 11.5 12 -.5 50 re f\n");
    poner(&t, "15 12 .5 50 re 12 16 24 .5 re 15 14 .5 12 re f\n");
    pdf p = pdf_de(&t, LADO);
    uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4];
    pintar(&p, 1, a);
    pintar(&p, 8, b);
    COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "las tiras de ejes cambian al repartir las filas");
    for (int y = 0; y < LADO; y++) {
        for (int x = 0; x < LADO; x++) {
            bool cubre = ((y == 3 || y == 8) && x >= 2 && x < 62) || (x == 4 && y >= 12 && y < 62);
            cubre = cubre || (x == 15 && y >= 12 && y < 62) || (y == 16 && x >= 12 && x < 36);
            int gris = a[4 * ((LADO - 1 - y) * LADO + x)];
            if (x == 15 && y == 16) {
                COMPROBAR(gris == 64, "tiras cruzadas: gris %d en vez de 64", gris);
                continue;
            }
            COMPROBAR(cubre ? (gris == 127 || gris == 128) : gris == 255, "tiras (%d, %d): gris %d", x, y, gris);
        }
    }
    free(t.b);
    pdf_liberar(&p);
}

int main(void) {
    tiras_de_ejes();
    ordenados(MUCHOS);
    ordenados(POCOS);
    pdf sep = pdf_agujas(SEPARADO), uni = pdf_agujas(UNIDO), gir = pdf_agujas(GIRADO);
    static uint8_t a[LADO * LADO * 4], b[LADO * LADO * 4], c[LADO * LADO * 4], d[LADO * LADO * 4];
    pintar(&sep, 8, a);
    pintar(&uni, 8, b);
    pintar(&uni, 1, c);
    pintar(&gir, 8, d);
    COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "las agujas unidas por tramos de ida y vuelta no dan lo mismo que separadas");
    COMPROBAR(memcmp(b, c, sizeof(b)) == 0, "las agujas unidas dan otra imagen con 1 y con 8 hilos");
    COMPROBAR(memcmp(a, d, sizeof(a)) == 0, "las agujas desde otro vértice y en el otro sentido no dan lo mismo");
    int pintados = 0;
    for (size_t i = 0; i < sizeof(a); i += 4) pintados += a[i] < 250;
    COMPROBAR(pintados > LADO * LADO / 8, "casi nada pintado (%d píxeles)", pintados);
    pdf_liberar(&sep);
    pdf_liberar(&uni);
    pdf_liberar(&gir);

    texto ca = {0}, cr = {0}, cg = {0};
    abanico(&ca, false);
    abanico(&cr, true);
    gruesos(&cg);
    pdf ab = pdf_de(&ca, LADO), ar = pdf_de(&cr, LADO), gr = pdf_de(&cg, LADO);
    pintar(&ab, 8, a);
    pintar(&ab, 1, b);
    pintar(&ar, 8, c);
    COMPROBAR(memcmp(a, b, sizeof(a)) == 0, "el abanico da otra imagen con 1 y con 8 hilos");
    COMPROBAR(memcmp(a, c, sizeof(a)) == 0, "el abanico escrito al revés no da lo mismo");
    int claros = 0;
    for (int y = 0; y < LADO; y++)
        for (int x = 0; x < LADO; x++)
            if (hypot(x + 0.5 - 32.3, y + 0.5 - (LADO - 31.7)) < 28.0) claros += a[(y * LADO + x) * 4] > 1;
    COMPROBAR(claros == 0, "el abanico no sale opaco por dentro (%d píxeles claros)", claros);
    pintar(&gr, 8, d);
    int medio = 0;
    for (int y = 0; y < LADO; y++) {
        const uint8_t *f = d + (size_t)y * LADO * 4;
        medio += f[31 * 4] == 0 && f[32 * 4] >= 120 && f[32 * 4] <= 135 && f[33 * 4] == 255;
    }
    COMPROBAR(medio == LADO, "las copias del polígono grueso no dejan la columna 32 a medias (%d filas bien)", medio);
    free(ca.b);
    free(cr.b);
    free(cg.b);
    pdf_liberar(&ab);
    pdf_liberar(&ar);
    pdf_liberar(&gr);
    return resultado("contornos");
}
