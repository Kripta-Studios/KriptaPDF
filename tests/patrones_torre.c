/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los patrones de mosaico encadenados (Kripta Studios; ISO 32000-1, 8.7.3): torres de dos patrones por piso, cada
 * uno con el fondo lleno de los dos del piso siguiente y una figura encima, que son 2^pisos caminos de uso. Con figuras
 * que tapan una parte f de la celda, cada piso aporta f(1 - f)^k del color medio de la página, que es lo que se comprueba:
 * ni un piso en blanco, ni tinta perdida. También con 1 y con 8 hilos, y sin que el tiempo crezca con los caminos. Sale
 * con 0 si todo va bien. */
#include <math.h>
#include <time.h>

#include "prueba.h"

enum { LADO = 300 };

typedef struct figura {
    const char *nombre, *ops;
    double tapa; /* parte de la celda que cubre */
} figura;

static const figura figuras[] = {
    {"trazo a tope", "30 w 20 50 m 80 50 l S", 0.18},
    {"trazo redondo", "1 J 20 w 30 30 m 70 70 l S", 0.1445530},
    {"guiones", "30 w [10 5] 0 d 20 50 m 80 50 l S", 0.12},
    {"trazo de menos de un píxel", "0 J 2 w 5 10 m 95 10 l 5 30 m 95 30 l 5 50 m 95 50 l 5 70 m 95 70 l 5 90 m 95 90 l S", 0.09},
    {"recorte", "q 10 10 m 90 10 l 10 90 l h W n 0 0 100 100 re f Q", 0.32},
    {"recorte con W*", "q 10 10 80 80 re 30 30 40 40 re W* n 0 0 100 100 re f Q", 0.48},
    {"transparencia", "/T gs 10 10 80 80 re f", 0.32},
    {"formulario", "q .8 0 0 .8 10 10 cm /F Do Q", 0.32},
};

/* La torre con la figura n en una celda de 100; cada piso, girado y a `escala` del anterior. */
static void torre(int n, int pisos, double escala) {
    enum { PRIMERO = 6 };
    const double c = escala * 0.96, s = escala * 0.28;
    pdf doc = {0};
    pdf_arbol(&doc, 1, 3, 1);
    pdf_objeto(&doc, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents 4 0 R"
                     " /Resources << /Pattern << /A %d 0 R >> >> >>", PRIMERO);
    pdf_contenido(&doc, "/Pattern cs /A scn 0 0 300 300 re f");
    const char *forma = "0 0 50 100 re f";
    pdf_flujo(&doc, forma, strlen(forma), "/Type /XObject /Subtype /Form /BBox [0 0 100 100] /Resources << >>");
    for (int k = 0; k < pisos; k++) {
        for (int v = 0; v < 2; v++) {
            const int hijo = PRIMERO + 2 * (k + 1);
            texto t = {0}, r = {0};
            if (k + 1 < pisos) {
                poner(&t, "/Pattern cs /A scn 0 0 50 100 re f /B scn 50 0 50 100 re f ");
                poner(&r, "/Pattern << /A %d 0 R /B %d 0 R >>", hijo, hijo + 1);
            }
            const char *color = k & 1 ? "0 0 1" : "1 0 0";
            poner(&t, "%s rg %s RG %s", color, color, figuras[n].ops);
            pdf_flujo(&doc, t.b, t.n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 100] /XStep 100"
                      " /YStep 100 /Matrix [%.6f %.6f %.6f %.6f 0 0] /Resources << /XObject << /F 5 0 R >>"
                      " /ExtGState << /T << /ca .5 >> >> %s >>", k ? c : 0.6, k ? (v ? -s : s) : 0.0, k ? (v ? s : -s) : 0.0,
                      k ? c : 0.6, r.b ? r.b : "");
            free(t.b);
            free(r.b);
        }
    }
    pdf_acabar(&doc);

    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&doc);
    const clock_t t0 = clock();
    dibujar_igual(d, 0, LADO, px);
    const double seg = (double)(clock() - t0) / CLOCKS_PER_SEC;
    double es[2] = {0.0, 0.0}, blanco = 1.0, hay[3] = {0.0, 0.0, 0.0};
    for (int k = 0; k < pisos; k++) {
        es[k & 1] += blanco * figuras[n].tapa;
        blanco *= 1.0 - figuras[n].tapa;
    }
    for (size_t i = 0; i < (size_t)LADO * LADO; i++) {
        for (int e = 0; e < 3; e++) hay[e] += px[i * 4 + (size_t)e];
    }
    for (int e = 0; e < 3; e++) hay[e] /= (double)LADO * LADO;
    const double quiero[3] = {255.0 * (es[0] + blanco), 255.0 * blanco, 255.0 * (es[1] + blanco)};
    for (int e = 0; e < 3; e++) {
        COMPROBAR(fabs(hay[e] - quiero[e]) <= 6.0, "%s, %d pisos a %.2f: medio %.1f %.1f %.1f y no %.1f %.1f %.1f",
                  figuras[n].nombre, pisos, escala, hay[0], hay[1], hay[2], quiero[0], quiero[1], quiero[2]);
    }
    COMPROBAR(seg < 30.0, "%s, %d pisos a %.2f: %.1f s de CPU", figuras[n].nombre, pisos, escala, seg);
    bp_close(d);
    pdf_liberar(&doc);
}

/* La página 1 rellena con un patrón que usa 4090 formularios y otro patrón, el de la página 2: así no caben en el árbol, y
 * solo el segundo, sí. La página 2 se ve igual antes y después de dibujar la 1. */
static void orden(void) {
    enum { PATRON = 7, FORMA = 9 };
    pdf p = {0};
    pdf_arbol(&p, 2, 3, 2);
    for (int i = 0; i < 2; i++) {
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents %d 0 R"
                       " /Resources << /Pattern << /P %d 0 R >> >> >>", 4 + 2 * i, PATRON + i);
        pdf_contenido(&p, "/Pattern cs /P scn 0 0 300 300 re f");
    }
    for (int i = 0; i < 2; i++) {
        texto c = {0};
        for (int k = 0; k < (i ? 20 : 4090); k++) poner(&c, "/F Do ");
        poner(&c, "%s", i ? "1 0 0 rg 10 10 m 90 30 l 40 90 l f" : "/Pattern cs /P scn 0 0 100 100 re f");
        pdf_flujo(&p, c.b, c.n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 100] /XStep 100"
                  " /YStep 100 /Matrix [.031 .005 -.004 .029 0 0] /Resources << /XObject << /F %d 0 R >>"
                  " /Pattern << /P %d 0 R >> >>", FORMA, PATRON + 1);
        free(c.b);
    }
    const char *forma = "0 1 0 rg 0 0 10 10 re f";
    pdf_flujo(&p, forma, strlen(forma), "/Type /XObject /Subtype /Form /BBox [0 0 100 100]");
    pdf_acabar(&p);
    static uint8_t antes[LADO * LADO * 4], px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 1, LADO, antes);
    dibujar_igual(d, 0, LADO, px);
    dibujar_igual(d, 1, LADO, px);
    COMPROBAR(memcmp(antes, px, sizeof(px)) == 0, "la página 2 cambia tras dibujar la 1");
    bp_close(d);
    pdf_liberar(&p);
}

/* Una cadena de 45 patrones y, bajo ella, dos ramas de 20 que llenan de rojo y de azul media celda cada una. Se ven las dos
 * sean cuales sean los números de sus objetos: aquí, los de una son los de la otra más 4096. */
static void ramas(void) {
    enum { TRONCO = 45, RAMA = 20, PRIMERO = 5, ROJA = PRIMERO + TRONCO, AZUL = ROJA + 4096 };
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents 4 0 R"
                   " /Resources << /Pattern << /A %d 0 R >> >> >>", PRIMERO);
    pdf_contenido(&p, "/Pattern cs /A scn 0 0 300 300 re f");
    for (int i = PRIMERO; i < AZUL + RAMA; i++) {
        if (i >= ROJA + RAMA && i < AZUL) {
            pdf_objeto(&p, "null");
            continue;
        }
        const bool parte = i == ROJA - 1, fin = i == ROJA + RAMA - 1 || i == AZUL + RAMA - 1;
        texto c = {0};
        poner(&c, "q 0 0 m 1 0 l 0 1 l h W n 0 1 0 rg 0 0 1 1 re f Q "); /* así no cabe en el árbol */
        if (fin) poner(&c, "%s rg 0 0 100 100 re f", i < AZUL ? "1 0 0" : "0 0 1");
        else if (parte) poner(&c, "/Pattern cs /A scn 0 0 50 100 re f /B scn 50 0 50 100 re f");
        else poner(&c, "/Pattern cs /A scn 0 0 100 100 re f");
        pdf_flujo(&p, c.b, c.n, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 100 100] /XStep 100"
                  " /YStep 100 /Matrix [.1 0 0 .1 0 0] /Resources << /Pattern << /A %d 0 R /B %d 0 R >> >>",
                  fin ? 1 : i + 1, parte ? AZUL : 1);
        free(c.b);
    }
    pdf_acabar(&p);
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    double hay[3] = {0.0, 0.0, 0.0};
    for (size_t i = 0; i < (size_t)LADO * LADO * 4; i++) {
        if (i % 4 < 3) hay[i % 4] += px[i] / ((double)LADO * LADO);
    }
    COMPROBAR(fabs(hay[0] - 127.5) < 6.0 && hay[1] < 6.0 && fabs(hay[2] - 127.5) < 6.0,
              "dos ramas: medio %.1f %.1f %.1f y no 127.5 0 127.5", hay[0], hay[1], hay[2]);
    bp_close(d);
    pdf_liberar(&p);
}

/* Miles de rellenos pequeños: con `patrones` patrones que comparten /Resources con `formularios` formularios, y pueden
 * usarse unos a otros aunque ninguno lo haga, o con una torre de ellos. El coste no debe ser el de recorrerlos o pintarlos
 * todos en cada relleno. */
static void coste(int rellenos, int patrones, int formularios, bool cadena) {
    enum { COMUNES = 5, PRIMERO = 6 };
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 300] /Contents 4 0 R /Resources 5 0 R >>");
    texto c = {0}, r = {0};
    poner(&c, "/Pattern cs ");
    for (int i = 0; i < rellenos; i++) {
        poner(&c, "/P%d scn %d %d 3 3 re f ", cadena ? 0 : i % patrones, i % 75 * 4, i / 75 % 75 * 4);
    }
    pdf_contenido(&p, c.b);
    free(c.b);
    poner(&r, "<< /ExtGState << /T << /ca .5 >> >> /Pattern << ");
    for (int i = 0; i < (cadena ? 1 : patrones); i++) poner(&r, "/P%d %d 0 R ", i, PRIMERO + i);
    poner(&r, ">> /XObject << ");
    for (int i = 0; i < formularios; i++) poner(&r, "/F%d %d 0 R ", i, PRIMERO + patrones + i);
    pdf_objeto(&p, "%s >> >>", r.b);
    free(r.b);
    static const char celda[] = "/T gs 1 0 0 rg 0 0 6 6 re f /Pattern cs /A scn 1 1 3 3 re f";
    for (int i = 0; i < patrones; i++) {
        const size_t largo = cadena && i + 1 < patrones ? sizeof(celda) - 1 : 27;
        texto suyos = {0};
        if (cadena) poner(&suyos, "<< /ExtGState << /T << /ca .5 >> >> /Pattern << /A %d 0 R >> >>", PRIMERO + i + 1);
        else poner(&suyos, "%d 0 R", COMUNES);
        pdf_flujo(&p, celda, largo, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 10 10] /XStep 10"
                  " /YStep 10 /Matrix [.31 .05 -.04 .3 0 0] /Resources %s", suyos.b);
        free(suyos.b);
    }
    for (int i = 0; i < formularios; i++) {
        pdf_flujo(&p, "n", 1, "/Type /XObject /Subtype /Form /BBox [0 0 9 9] /Resources %d 0 R", COMUNES);
    }
    pdf_acabar(&p);
    static uint8_t px[LADO * LADO * 4];
    bp_doc *d = pdf_abrir(&p);
    const clock_t t0 = clock();
    dibujar_igual(d, 0, LADO, px);
    const double seg = (double)(clock() - t0) / CLOCKS_PER_SEC;
    COMPROBAR(seg < 30.0, "%d rellenos, %d patrones%s y %d formularios: %.1f s de CPU", rellenos, patrones,
              cadena ? " en torre" : "", formularios, seg);
    const uint8_t *q = px + ((size_t)(LADO - 2) * LADO + 1) * 4u;
    COMPROBAR(q[0] > q[1] + 20, "el primer relleno no se ve: %d %d %d", q[0], q[1], q[2]);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    for (int n = 0; n < (int)(sizeof(figuras) / sizeof(figuras[0])); n++) {
        torre(n, 6, 0.1);
        torre(n, 42, 0.1);
    }
    torre(4, 200, 0.1);
    torre(4, 60, 0.9);
    orden();
    ramas();
    coste(3000, 1, 200, false);
    coste(3000, 300, 0, false);
    coste(2000, 12, 0, true);
    coste(2000, 30, 0, true);
    if (fallos == 0) printf("patrones encadenados: bien\n");
    return fallos != 0;
}
