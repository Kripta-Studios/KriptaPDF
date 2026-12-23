/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las piezas subpíxel (Kripta Studios): segmentos de menos de un píxel con los tres remates y polígonos convexos
 * diminutos rellenos. Con KRIPTA_PUNTOS, una serie de la misma pintura se compone como su unión y con áreas exactas.
 *  - Una sola pieza en un píxel lo cubre lo que mide (ISO 32000-1, 8.4.3.3 y 8.5.3), esté donde esté y con cualquier CTM.
 *  - Muchas que tapan un píxel lo dejan de su color, el de la última serie, sin rastro de lo de debajo.
 *  - El mismo dibujo sale igual con un contenido corto (intérprete general) y con uno de más de 16 MiB en dos flujos (la
 *    ruta por trozos), con las piezas seguidas (las lee un lector aparte) o separadas por un operador que no pinta, y con
 *    1, 4 y 8 hilos; también lo que no es de una serie: alfa, guiones, recortes, colores alternos, cóncavos, varios
 *    subcaminos. Sale con 0 si todo va bien. */
#include <math.h>

#include "prueba.h"
#include "kripta_profile.h"

enum { LADO = 100, GRANDE = 17 << 20 };
#define N_DE(t) (sizeof(t) / sizeof((t)[0]))

static void pintar(const pdf *p, int hilos, uint8_t *px) {
    memset(px, 0, LADO * LADO * 4);
    bp_doc *d = pdf_abrir(p);
    dibujar(d, 0, LADO, LADO, hilos, px);
    bp_close(d);
}

/* Una página de 100 x 100, un píxel por unidad, con el contenido en dos flujos Flate partidos por un blanco. */
static pdf pdf_de_prueba(const texto *t) {
    size_t corte = t->n / 4 * 3;
    while (t->b[corte] != ' ') corte++;
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 100 100] /Contents [4 0 R 5 0 R]"
                   " /Resources << /ExtGState << /M << /CA 0.5 /ca 0.5 >> /N << /CA 1 /ca 1 >> >> >> >>");
    for (int i = 0; i < 2; i++) {
        texto z = i == 0 ? zlib_sin_comprimir(t->b, corte) : zlib_sin_comprimir(t->b + corte, t->n - corte);
        pdf_flujo(&p, z.b, z.n, "/Filter /FlateDecode");
        free(z.b);
    }
    pdf_acabar(&p);
    return p;
}

#if defined(KRIPTA_PUNTOS)
/* ---- Áreas ---- */

#define PI 3.14159265358979323846
static const struct {
    const char *nombre, *estado, *pieza; /* alrededor del origen */
    double area;
} sueltas[] = {
    {"segmento, remate plano", "0 J 0.2 w", "-0.2 0 m 0.2 0 l S", 0.08},
    {"segmento, remate cuadrado", "2 J 0.2 w", "-0.2 0 m 0.2 0 l S", 0.12},
    {"segmento, remate redondo", "1 J 0.2 w", "-0.2 0 m 0.2 0 l S", 0.08 + PI * 0.01},
    {"segmento cortísimo, plano", "0 J 0.4 w", "0 0 m 0 0.01 l S", 0.004},
    {"segmento cortísimo, cuadrado", "2 J 0.4 w", "0 0 m 0 -0.01 l S", 0.164},
    {"segmento oblicuo", "0 J 0.1 w", "-0.15 -0.2 m 0.15 0.2 l S", 0.05},
    {"segmento con CTM no uniforme", "0 J 0.1 w 2 0 0 0.5 0 0 cm", "-0.1 0 m 0.1 0 l S", 0.02},
    {"segmento con CTM sesgada", "2 J 0.1 w 1 0.5 -0.5 1 0 0 cm", "-0.1 0 m 0.1 0 l S", 0.0375},
    {"triángulo", "", "-0.3 -0.3 m 0.3 -0.3 l -0.3 0.3 l h f", 0.18},
    {"triángulo sin cerrar, f*", "", "-0.3 -0.3 m -0.3 0.3 l 0.3 -0.3 l f*", 0.18},
    {"rectángulo", "", "-0.1 -0.35 0.2 0.7 re f", 0.14},
    {"rectángulo al revés", "", "0.1 0.35 -0.2 -0.7 re f", 0.14},
    {"rombo", "", "0 -0.3 m 0.2 0 l 0 0.3 l -0.2 0 l h f", 0.12},
    {"hexágono", "", "0.2 0 m 0.1 0.17 l -0.1 0.17 l -0.2 0 l -0.1 -0.17 l 0.1 -0.17 l h F", 0.102},
};

/* Cada pieza, detrás de una serie negra que ya ha abierto la racha, en el centro de un píxel, en el lado común de dos y en la
 * esquina de cuatro. */
static void areas(void) {
    static uint8_t px[LADO * LADO * 4];
    texto t = {0};
    static const double en[3] = {0.5, 0.0, 0.0};
    for (size_t k = 0; k < N_DE(sueltas); k++) {
        t.n = 0;
        poner(&t, "0 g 0 G 0.3 w 1 J\n");
        for (int i = 0; i < 40; i++) poner(&t, "2 2 0.5 0.5 re f\n");
        for (int j = 0; j < 3; j++) {
            poner(&t, "q 1 0 0 1 %.2f %.2f cm %s %s Q\n", 30.0 + 10 * j + en[j], 50.0 + (j < 2 ? 0.5 : 0.0), sueltas[k].estado,
                  sueltas[k].pieza);
        }
        pdf doc = pdf_de_prueba(&t);
        pintar(&doc, 1, px);
        for (int j = 0; j < 3; j++) {
            double suma = 0.0;
            for (int y = 47; y < 53; y++) {
                for (int x = 27 + 10 * j; x < 33 + 10 * j; x++) suma += (255 - px[4 * (y * LADO + x)]) / 255.0;
            }
            COMPROBAR(fabs(suma - sueltas[k].area) < 0.009, "%s, %s: cubre %.4f y mide %.4f", sueltas[k].nombre,
                      j == 0 ? "en un píxel" : j == 1 ? "entre dos" : "entre cuatro", suma, sueltas[k].area);
        }
        pdf_liberar(&doc);
    }
    /* Dos series que tapan los mismos 10 x 10 píxeles, la segunda roja, y remates que no pintan. */
    t.n = 0;
    for (int s = 0; s < 2; s++) {
        poner(&t, "%s rg\n", s ? "1 0 0" : "0 0 0");
        for (int i = 0; i < 40; i++) poner(&t, "2 2 0.5 0.5 re f\n"); /* las primeras de una serie no son de la unión */
        for (int i = 0; i < 80 * 80; i++) poner(&t, "%.3f %.3f 0.125 0.125 re f\n", 20 + 0.125 * (i % 80), 20 + 0.125 * (i / 80));
    }
    poner(&t, "0 0 1 RG 0.5 w 0 J\n");
    for (int i = 0; i < 100; i++) poner(&t, "%.2f 70 m %.2f 70 l S\n", 20 + 0.1 * i, 20 + 0.1 * i);
    pdf doc = pdf_de_prueba(&t);
    pintar(&doc, 1, px);
    int mal = 0, tinta = 0;
    for (int i = 0; i < 100; i++) {
        const uint8_t *q = &px[4 * ((70 + i / 10) * LADO + 20 + i % 10)];
        mal += q[0] != 255 || q[1] != 0 || q[2] != 0;
    }
    for (int i = 0; i < LADO * 40; i++) tinta += px[4 * i] != 255;
    COMPROBAR(mal == 0, "la serie roja deja ver lo de debajo en %d píxeles", mal);
    COMPROBAR(tinta == 0, "segmentos de longitud cero con remate plano: %d píxeles con tinta", tinta);
    pdf_liberar(&doc);
    free(t.b);
}
#endif

/* ---- El mismo dibujo por todas las rutas ---- */

/* La pieza k del caso c. */
static const char *const casos[] = {
    "segmentos horizontales", "segmentos en todas las direcciones", "cuadros en los dos sentidos", "triángulos",
    "puntos, segmentos y cuadros mezclados", "colores alternos", "escritos de muchas maneras", "alfa y vuelta",
    "guiones", "recortes", "CTM que cambia", "no convexos y varios subcaminos", "grosor cero y grandes", "f* y B",
};

static void pieza(texto *t, size_t c, unsigned k) {
    const double x = 8.0 + 0.037 * (k % 2003), y = 8.0 + 0.41 * (k / 2003 % 199);
    const unsigned tramo = k / 3000;
    if (k == 0) poner(t, "0.2 0.4 0.1 RG 0.2 0.4 0.1 rg 0.15 w %d J\n", (int)(c % 3));
    switch (c) {
    case 0: poner(t, "%.3f %.3f m %.3f %.3f l S\n", x, y, x + 0.05, y); break;
    case 1: {
        static const double dx[8] = {0.1, 0.07, 0, -0.07, -0.1, -0.07, 0, 0.07}, dy[8] = {0, 0.07, 0.1, 0.07, 0, -0.07, -0.1, -0.07};
        if (k % 500 == 0) poner(t, "%u J\n", k / 500 % 3);
        poner(t, "%.3f %.3f m %.3f %.3f l S\n", x, y, x + dx[k / 40 % 8], y + dy[k / 40 % 8]);
        break;
    }
    case 2:
        if (k / 100 % 2) poner(t, "%.3f %.3f 0.12 0.12 re f\n", x, y);
        else poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l %.3f %.3f l h f\n", x, y, x, y + 0.12, x + 0.12, y + 0.12, x + 0.12, y);
        break;
    case 3: poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l%s f\n", x, y, x + 0.3, y + 0.05, x + 0.1, y + 0.2, k / 90 % 2 ? " h" : ""); break;
    case 4:
        if (k % 700 < 200) poner(t, "%.3f %.3f m %.3f %.3f l S\n", x, y, x, y);
        else if (k % 700 < 450) poner(t, "%.3f %.3f m %.3f %.3f l S\n", x, y, x, y - 0.1);
        else poner(t, "%.3f %.3f 0.1 -0.1 re f\n", x, y);
        break;
    case 5:
        if (k % 37 == 0) poner(t, "%s rg\n", k / 37 % 2 ? "0.9 0.1 0" : "0 0.2 0.8");
        poner(t, "%.3f %.3f 0.3 0.3 re f\n", x, y);
        break;
    case 6: {
        static const char *const como[] = {"%.3f %.3f m %.3f %.3f l S\n", "%.4f %.3f m\r\n%.3f %.5f l\nS\n", "+%.3f %.3f m %09.3f %.3f l  S ",
                                           "%.3f\t%.3f m%% a\n%.3f %.3f l S\n", "%.3f %.3f m %.3f %.3f l S /P MP\n"};
        poner(t, como[k % 53 == 0 ? k / 53 % 5 : k / 600 % 5], x, y, x + 0.09, y + 0.03);
        break;
    }
    case 7:
        if (k % 3000 == 0) poner(t, tramo % 2 ? "/M gs\n" : "/N gs\n");
        poner(t, "%.3f %.3f 0.2 0.2 re f\n", x, y);
        break;
    case 8:
        if (k % 3000 == 0) poner(t, tramo % 2 ? "[0.02] 0 d\n" : "[] 0 d\n");
        poner(t, "%.3f %.3f m %.3f %.3f l S\n", x, y, x + 0.1, y);
        break;
    case 9:
        if (k % 3000 == 0) poner(t, "%sq %u %u 30 40 re W n\n", k ? "Q " : "", 10 + tramo % 5 * 7, 4 + tramo % 3 * 4);
        poner(t, "%.3f %.3f 0.2 0.1 re f\n", x, y);
        break;
    case 10:
        if (k % 3000 == 0) poner(t, "%sq 0.9 0.%u -0.%u 1 %u 2 cm\n", k ? "Q " : "", tramo % 9, tramo % 4, tramo % 5);
        poner(t, "%.3f %.3f m %.3f %.3f l S\n", x, y, x + 0.1, y + 0.1);
        break;
    case 11:
        if (k % 90 < 60) poner(t, "%.3f %.3f m %.3f %.3f l %.3f %.3f l %.3f %.3f l h f\n", x, y, x + 0.4, y, x + 0.1, y + 0.1, x, y + 0.4);
        else poner(t, "%.3f %.3f 0.1 0.1 re %.3f %.3f 0.1 0.1 re f\n", x, y, x + 0.05, y + 0.05);
        break;
    case 12:
        if (k % 1000 == 0) poner(t, k / 1000 % 2 ? "0 w\n" : "0.15 w\n");
        if (k % 997 == 5) poner(t, "%.3f %.3f 3 2 re f\n", x, y);
        else poner(t, "%.3f %.3f m %.3f %.3f l S\n", x, y, x + 0.06, y + 0.02);
        break;
    default:
        if (k % 501 == 500) poner(t, "%.3f %.3f 0.3 0.3 re B\n", x, y);
        else poner(t, "%.3f %.3f 0.15 0.2 re f*\n", x, y);
        break;
    }
}

/* n piezas del caso c, o las que hagan falta para llegar a GRANDE; con separadas, un operador que no pinta detrás de cada
 * una; con relleno, órdenes sin efecto hasta GRANDE. */
static unsigned contenido(texto *t, size_t c, unsigned n, bool separadas, bool relleno) {
    unsigned k = 0;
    t->n = 0;
    for (; n ? k < n : t->n < (size_t)GRANDE; k++) {
        pieza(t, c, k);
        if (separadas) poner(t, "0 i\n");
        while (relleno && t->n < (size_t)GRANDE / n * (size_t)(k + 1)) anadir(t, "0 0 m n\n", 8);
    }
    if (c == 9 || c == 10) poner(t, "Q\n");
    return k;
}

static void comparar(const texto *t, const uint8_t *ref, int hilos, size_t c, const char *que) {
    static uint8_t px[LADO * LADO * 4];
    pdf doc = pdf_de_prueba(t);
    pintar(&doc, hilos, px);
    size_t dif = 0;
    for (size_t i = 0; i < sizeof(px); i++) dif += ref[i] != px[i];
    COMPROBAR(dif == 0, "%s, %s, %d hilos: %zu bytes distintos", casos[c], que, hilos, dif);
    pdf_liberar(&doc);
}

static void rutas(void) {
    static uint8_t ref[LADO * LADO * 4];
    texto t = {0};
    for (size_t c = 0; c < N_DE(casos); c++) {
        enum { CORTAS = 9100 };
        contenido(&t, c, CORTAS, false, false);
        pdf doc = pdf_de_prueba(&t);
        pintar(&doc, 1, ref);
        pdf_liberar(&doc);
        size_t tinta = 0;
        for (size_t i = 0; i < sizeof(ref); i += 4) tinta += ref[i + 2] < 250;
        COMPROBAR(tinta > 30, "%s: solo %zu píxeles con tinta", casos[c], tinta);
        comparar(&t, ref, 8, c, "corto");
        contenido(&t, c, CORTAS, true, false);
        comparar(&t, ref, 1, c, "corto y separadas");
        contenido(&t, c, CORTAS, false, true);
        comparar(&t, ref, 1, c, "con relleno");
        comparar(&t, ref, 8, c, "con relleno");
        /* Seguidas en un contenido grande: los hilos las leen de una vez y adelantan lo que pintan. */
        const unsigned n = contenido(&t, c, 0, false, false);
        doc = pdf_de_prueba(&t);
        pintar(&doc, 1, ref);
        pdf_liberar(&doc);
        comparar(&t, ref, 4, c, "grande");
        comparar(&t, ref, 8, c, "grande");
        contenido(&t, c, n, true, false);
        comparar(&t, ref, 8, c, "grande y separadas");
    }
    free(t.b);
}

int main(void) {
#if defined(KRIPTA_PUNTOS)
    areas();
#endif
    rutas();
    return resultado("piezas");
}
