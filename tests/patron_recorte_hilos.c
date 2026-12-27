/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de un relleno con patrón de mosaico dentro de un recorte (Kripta Studios): el mismo dibujo, escrito en un flujo corto
 * o en uno de más de 16 MiB, que se pinta por bandas, da los mismos píxeles con 1, 4 y 8 hilos. El mosaico se dibuja según la
 * caja que se le pide, y esa caja no puede depender de lo que se sepa del recorte. Sale con 0 si todo va bien. */
#include "bp_internal.h"
#include "prueba.h"

enum { LADO = 300, MIB = 1 << 20 };

#define CIRCULO(x0, x1, x2, x3, x4) /* centro en (x2, x2) */ \
    x4 " " x2 " m " x4 " " x3 " " x3 " " x4 " " x2 " " x4 " c " x1 " " x4 " " x0 " " x3 " " x0 " " x2 " c " \
    x0 " " x1 " " x1 " " x0 " " x2 " " x0 " c " x3 " " x0 " " x4 " " x1 " " x4 " " x2 " c h"
#define GRANDE CIRCULO("22.3", "79.8", "150.4", "221", "278.5")
#define CHICO CIRCULO("60.1", "82.7", "110.3", "137.9", "160.5")

static const struct {
    const char *nombre, *dibujo;
} casos[] = {
    {"girado, círculo", "q " GRANDE " W n /CP cs 1 0 .5 /G scn 0 0 300 300 re f Q"},
    {"girado, círculo pequeño", "q " CHICO " W n /CP cs 0 .4 .9 /G scn 0 0 300 200 re f Q"},
    {"girado, rectángulo", "q 41 33 97 120 re W n /CP cs 1 0 .5 /G scn 0 0 300 300 re f Q"},
    {"girado, dos recortes", "q " GRANDE " W n 60 20 150 190 re W n /CP cs 0 .5 .2 /G scn 0 0 300 300 re f Q"},
    {"girado, recorte partido", "q 20 30 50 60 re 190 170 80 90 re W n /CP cs .5 0 1 /G scn 0 0 300 300 re f Q"},
    {"girado, fuera del recorte", "q 20 30 50 60 re W n .8 g 0 0 300 300 re f /CP cs .5 0 1 /G scn 100 100 90 90 re f Q"},
    {"derecho, círculo", "q " GRANDE " W n /Pattern cs /D scn 0 0 300 300 re f Q"},
    {"uno tras otro", "q " CHICO " W n /CP cs 1 0 .5 /G scn 0 0 300 300 re f 0 0 1 /G scn 50 90 200 40 re f Q "
                      "q " GRANDE " W n 200 10 60 250 re W n /Pattern cs /D scn 0 0 300 300 re f Q"},
};
enum { CASOS = sizeof(casos) / sizeof(casos[0]) };

static bp_doc *documento(pdf *p, const char *dibujo, size_t relleno) {
    texto c = {0};
    if (relleno) {
        hacer_sitio(&c, relleno + 2);
        c.b[c.n++] = '%';
        memset(c.b + c.n, '.', relleno);
        c.n += relleno;
        c.b[c.n++] = '\n';
    }
    poner(&c, "%s", dibujo);
    texto z = zlib_sin_comprimir(c.b, c.n);
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Resources << /ColorSpace << /CP [/Pattern /DeviceRGB] >>"
                  " /Pattern << /G 5 0 R /D 6 0 R >> >> /Contents 4 0 R >>", LADO, LADO);
    pdf_flujo(p, z.b, z.n, "/Filter /FlateDecode");
    static const char girado[] = "0 0 4 4 re f 6 6 m 9 6 l 9 9 l h f", derecho[] = "1 0 0 rg 0 0 5 5 re f 0 0 1 rg 5 5 5 5 re f";
    pdf_flujo(p, girado, sizeof(girado) - 1, "/Type /Pattern /PatternType 1 /PaintType 2 /TilingType 1 /BBox [0 0 10 10]"
              " /XStep 8.3 /YStep 9.1 /Matrix [.9 .2 -.2 .9 3 4] /Resources << >>");
    pdf_flujo(p, derecho, sizeof(derecho) - 1, "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 10 10]"
              " /XStep 10 /YStep 10 /Resources << >>");
    pdf_acabar(p);
    free(c.b);
    free(z.b);
    return pdf_abrir(p);
}

int main(void) {
    static const int hilos[] = {1, 4, 8}, lados[] = {150, 200, LADO, 431};
    static uint8_t corto[431 * 431 * 4], px[431 * 431 * 4];
    for (int i = 0; i < CASOS; i++) {
        pdf p = {0}, q = {0};
        bp_doc *d = documento(&p, casos[i].dibujo, 0), *e = documento(&q, casos[i].dibujo, 17 * MIB);
        for (size_t l = 0; l < sizeof(lados) / sizeof(lados[0]); l++) {
            const int n = lados[l], total = n * n;
            dibujar(d, 0, n, n, 1, corto);
            int pintados = 0;
            for (int k = 0; k < total; k++) pintados += corto[4 * k] < 250 || corto[4 * k + 1] < 250 || corto[4 * k + 2] < 250;
            COMPROBAR(pintados > total / 100, "%s a %d: %d píxeles pintados", casos[i].nombre, n, pintados);
            for (size_t h = 0; h < sizeof(hilos) / sizeof(hilos[0]); h++) {
                dibujar(e, 0, n, n, hilos[h], px);
                int distintos = 0;
                for (int k = 0; k < total; k++) distintos += memcmp(px + 4 * k, corto + 4 * k, 4) != 0;
                COMPROBAR(distintos == 0, "%s a %d, %d hilos: %d píxeles distintos", casos[i].nombre, n, hilos[h], distintos);
            }
        }
        bp_close(d);
        bp_close(e);
        pdf_liberar(&p);
        pdf_liberar(&q);
    }
    return resultado("patron_recorte_hilos");
}
