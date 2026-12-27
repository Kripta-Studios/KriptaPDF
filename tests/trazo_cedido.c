/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de los trazos enormes en un /Contents que se pinta por bandas (Kripta Studios): con más de 65536 puntos y muchos
 * subtrayectos, el trazo se queda con su ruta y lo pintan otros hilos mientras se sigue leyendo. El mismo dibujo, escrito en
 * un flujo corto o en uno de más de 16 MiB, da los mismos píxeles con 1, 4, 8 y 16 hilos: lo que va antes queda debajo, lo
 * que va después, encima, y el trazo que además recorta (W S) recorta igual. También con poca memoria, donde los trazos
 * seguidos se esperan unos a otros o van por la ruta directa. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 320, SUBTRAYECTOS = 7000, PUNTOS = 10, MIB = 1 << 20, PIXELES = LADO * LADO };

#define FONDO "0 .6 .2 rg 40 40 200 200 re f\n"
#define ENCIMA "1 .8 0 rg 90 60 60 180 re f 0 0 1 RG 3 w 10 10 m 300 280 l S .4 w\n"
#define RECORTE "q 160 10 m 310 160 l 160 310 l 10 160 l h W n\n"

/* '#' es un trazo enorme sin su operador, distinto cada vez; '.' es lo mismo con subtrayectos de un solo punto. */
static const struct {
    const char *nombre, *dibujo;
} casos[] = {
    {"uno", FONDO ".4 w # S " ENCIMA},
    {"seguidos", FONDO ".4 w 1 0 0 RG # S 0 0 1 RG # S 0 1 0 RG # S 0 G # S 1 0 1 RG # S .5 G # S " ENCIMA},
    {"entre otras cosas", ".7 w # S " ENCIMA "1 0 0 RG # S " FONDO "0 1 1 RG # S 0 g 5 5 9 9 re f"},
    {"cerrado", FONDO "1.2 w 1 j # s 1 0 0 RG 1 J # s " ENCIMA},
    {"grueso", FONDO "3 w .3 G # S 1.9 w 1 0 0 RG # S " ENCIMA},
    {"con puntos", FONDO "1 J .5 w . S 1.5 w 1 0 0 RG . S " ENCIMA},
    {"translúcido", FONDO "/A gs 1.2 w # S .3 w # S " ENCIMA},
    {"fundido", FONDO "/M gs 1.2 w 0 .5 1 RG # S .3 w # S " ENCIMA},
    {"a guiones", FONDO "[3 2] 0 d .6 w # S [] 0 d 1 0 0 RG # S " ENCIMA},
    {"en un recorte", FONDO RECORTE ".5 w # S 1 0 0 RG # S Q 0 0 1 RG # S " ENCIMA},
    {"recorta", "q .4 w # W S " FONDO "Q 1 0 0 RG # S"},
    {"recorta par", "q .4 w 1 0 0 RG # S 0 G # W* S " FONDO ENCIMA "Q # S"},
    {"un recorte tras otro", "q .5 w " RECORTE "# S " RECORTE "1 0 0 RG # S Q 0 1 0 RG # S Q Q 0 0 1 RG # S"},
    {"nada", FONDO "/Z gs .4 w # S /O gs 1 0 0 1 9000 0 cm # S 1 0 0 1 -9000 0 cm " ENCIMA},
};
enum { CASOS = sizeof(casos) / sizeof(casos[0]) };

static uint32_t azar;
static double siguiente(double n) {
    azar = azar * 1103515245u + 12345u;
    return n * (double)(azar >> 8) / 16777216.0;
}

static void enorme(texto *c, bool puntos) {
    for (int k = 0; k < SUBTRAYECTOS; k++) {
        double x = siguiente(LADO + 20) - 10, y = siguiente(LADO + 20) - 10;
        poner(c, "%.1f %.1f m", x, y);
        if (puntos && k % 3 == 0) {
            poner(c, " %.1f %.1f l\n", x, y);
            continue;
        }
        for (int i = 1; i < (puntos ? PUNTOS * 3 / 2 : PUNTOS); i++) {
            x += siguiente(8) - 4;
            y += siguiente(8) - 4;
            poner(c, " %.1f %.1f l", x, y);
        }
        poner(c, "\n");
    }
}

static texto contenido(int caso, size_t relleno) {
    texto c = {0};
    azar = 11u + (uint32_t)caso;
    if (relleno) {
        hacer_sitio(&c, relleno + 2);
        c.b[c.n++] = '%';
        memset(c.b + c.n, '.', relleno);
        c.n += relleno;
        c.b[c.n++] = '\n';
    }
    for (const char *p = casos[caso].dibujo; *p; p++) {
        if (*p == '#') enorme(&c, false);
        else if (*p == '.' && p[1] == ' ' && p[2] == 'S') enorme(&c, true);
        else poner(&c, "%c", *p);
    }
    return c;
}

static bp_doc *documento(pdf *p, int caso, size_t relleno) {
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Resources << /ExtGState << /A << /CA .4 >> /Z << /CA 0 >>"
                  " /O << /CA 1 >> /M << /BM /Multiply >> >> >> /Contents 4 0 R >>", LADO, LADO);
    texto t = contenido(caso, relleno), z = zlib_sin_comprimir(t.b, t.n);
    pdf_flujo(p, z.b, z.n, "/Filter /FlateDecode");
    pdf_acabar(p);
    free(t.b);
    free(z.b);
    return pdf_abrir(p);
}

int main(void) {
    static const int hilos[] = {1, 4, 8, 16};
    static const size_t memoria[] = {0, 512}; /* MiB; 0, la de la máquina */
    static uint8_t corto[PIXELES * 4], px[PIXELES * 4];
    for (int i = 0; i < CASOS; i++) {
        pdf p = {0}, q = {0};
        bp_doc *d = documento(&p, i, 0), *e = documento(&q, i, 17 * MIB);
        dibujar(d, 0, LADO, LADO, 1, corto);
        int pintados = 0;
        for (int k = 0; k < PIXELES; k++) pintados += corto[4 * k] < 250 || corto[4 * k + 1] < 250 || corto[4 * k + 2] < 250;
        COMPROBAR(pintados > PIXELES / 8, "%s: %d píxeles pintados", casos[i].nombre, pintados);
        for (size_t m = 0; m < sizeof(memoria) / sizeof(memoria[0]); m++) {
            if (memoria[m]) e->mem_budget_bytes = memoria[m] * MIB;
            for (size_t h = 0; h < sizeof(hilos) / sizeof(hilos[0]); h++) {
                if (m ? hilos[h] != 8 : (hilos[h] == 1 || hilos[h] == 16) && i % 4 != (hilos[h] == 1)) continue;
                dibujar(e, 0, LADO, LADO, hilos[h], px);
                int distintos = 0;
                for (int k = 0; k < PIXELES; k++) distintos += memcmp(px + 4 * k, corto + 4 * k, 4) != 0;
                COMPROBAR(distintos == 0, "%s, %d hilos, %zu MiB: %d píxeles distintos", casos[i].nombre, hilos[h], memoria[m], distintos);
            }
        }
        bp_close(d);
        bp_close(e);
        pdf_liberar(&p);
        pdf_liberar(&q);
    }
    return resultado("trazo_cedido");
}
