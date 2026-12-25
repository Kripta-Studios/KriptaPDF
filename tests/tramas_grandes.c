/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de las series de rectas paralelas que se tocan en un /Contents grande (Kripta Studios): el mismo dibujo, escrito en un
 * flujo corto o repartido por uno que se lee por trozos en varios hilos (más de 4 MiB comprimidos) y que además se pinta por
 * bandas (más de 16 MiB), da los mismos píxeles, con 1, 4 y 8 hilos. Cada caso pone algo distinto entre las rectas: lo que no
 * pinta no corta la serie, y lo que la corta lo hace en todos los caminos. Lo que alarga el contenido son comentarios entre las
 * rectas, así que las series pasan de un trozo a otro. Sale con 0 si todo va bien. */
#include "prueba.h"

enum { LADO = 200, RECTAS = 24, MIB = 1 << 20 };

#define RECORTE "10 10 180 180 re 60 60 m 60 100 120 130 140 70 c h W* n"

typedef struct caso {
    const char *nombre, *antes, *entre; /* al principio, y delante de cada recta */
    double grosor, paso;
} caso;

static texto contenido(const caso *c, size_t relleno) {
    texto d = {0};
    poner(&d, "%s %.3f w\n", c->antes, c->grosor);
    for (int k = 0; k < RECTAS; k++) {
        if (relleno) {
            hacer_sitio(&d, relleno / RECTAS + 2);
            d.b[d.n++] = '%';
            memset(d.b + d.n, '.', relleno / RECTAS);
            d.n += relleno / RECTAS;
            d.b[d.n++] = '\n';
        }
        const double x = 20.0 + k * c->paso * 1.118034; /* la pendiente es 2 */
        poner(&d, "%s %.4f 20 m %.4f 180 l S\n", c->entre, x, x + 80.0);
    }
    return d;
}

static void dibujar_caso(const caso *c, size_t relleno, int hilos, uint8_t *px) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Resources << /ExtGState << /A << /CA .6 >> /Z << /CA 0 >>"
                   " >> >> /Contents 4 0 R >>", LADO, LADO);
    texto t = contenido(c, relleno), z = zlib_sin_comprimir(t.b, t.n);
    pdf_flujo(&p, z.b, z.n, "/Filter /FlateDecode");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 0, LADO, LADO, hilos, px);
    bp_close(d);
    free(t.b);
    free(z.b);
    pdf_liberar(&p);
}

int main(void) {
    static const caso casos[] = {
        {"nada", "", "", 1.6, 1.6},
        {"nada, translúcidas", "/A gs", "", 1.6, 1.6},
        {"nada, anchas", "", "", 5.0, 5.0},
        {"nada, se pisan", "/A gs", "", 2.5, 1.7},
        {"nada, sin tocarse", "", "", 1.2, 4.0},
        {"marcas y texto vacío", "", "/P BMC BT ET EMC", 1.6, 1.6},
        {"trayectos que no pintan", "/A gs", "5 5 m S 5 5 m n 5 5 m 5 5 l S 0 0 m 9 9 l n q /Z gs 9 9 m 90 90 l S Q", 1.6, 1.6},
        {"otro sistema", "", "Q q 1 0 0 1 .3 0 cm", 1.6, 1.6},
        {"un recorte", "", "q 0 0 200 200 re W n Q", 1.6, 1.6},
        {"un relleno", "/A gs", "1 0 0 rg 60 60 40 40 re f", 1.6, 1.6},
        {"un relleno que no se ve", "", "-9 -9 1 1 re f", 1.6, 1.6},
        {"otra recta", "/A gs", "20 100 m 180 90 l S", 1.6, 1.6},
        {"un punto", "/A gs", "1 J 100 100 m 100 100 l S 0 J", 1.6, 1.6},
        {"una pieza", "/A gs", "100 100 m 100.05 100 l S", 1.6, 1.6},
        {"nada, en un recorte", RECORTE, "", 1.6, 1.6},
        {"nada, translúcidas en un recorte", RECORTE " /A gs", "", 2.5, 1.7},
        {"q y Q, en un recorte", RECORTE, "q Q", 1.6, 1.6},
        {"otro recorte cada vez", "q", "Q q " RECORTE, 1.6, 1.6},
        {"un recorte de más cada dos", RECORTE, "q 30 30 140 140 re W n 20 100 m 180 90 l S Q", 1.6, 1.6},
        {"otro color", "", "0 G 40 40 m 120 200 l S 1 0 0 RG", 1.6, 1.6},
    };
    static const struct { const char *nombre; size_t bytes; } largos[] = {{"por trozos", 5 * MIB}, {"por bandas", 17 * MIB}};
    static const int hilos[] = {1, 4, 8};
    static uint8_t corto[LADO * LADO * 4], px[LADO * LADO * 4];
    for (size_t i = 0; i < sizeof(casos) / sizeof(casos[0]); i++) {
        dibujar_caso(&casos[i], 0, 1, corto);
        for (int l = -1; l < 2; l++) {
            for (int h = 0; h < 3; h++) {
                if (l == 1 && h == 1 && i % 4 != 0) continue;
                dibujar_caso(&casos[i], l < 0 ? 0 : largos[l].bytes, hilos[h], px);
                int distintos = 0;
                for (size_t k = 0; k < LADO * LADO; k++) distintos += memcmp(px + 4 * k, corto + 4 * k, 4) != 0;
                COMPROBAR(distintos == 0, "entre rectas, %s; %s con %d hilos: %d píxeles distintos", casos[i].nombre,
                          l < 0 ? "corto" : largos[l].nombre, hilos[h], distintos);
            }
        }
    }
    return resultado("tramas_grandes");
}
