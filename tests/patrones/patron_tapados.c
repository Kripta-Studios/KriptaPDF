/* SPDX-License-Identifier: AGPL-3.0-only */
/* Varios patrones con huecos rellenan el mismo sitio de una celda y pintan lo mismo: se ve como con uno solo (ISO 32000-1,
 * 8.7.3.1). Pintados aparte y compuestos uno sobre otro, el borde sale varias veces, 1 - (1 - a)^n, y se oscurece. Y si en cada
 * nivel hay dos distintos, los caminos hasta el fondo se doblan: tiene que acabar igual de pronto. */
#include <math.h>
#include <time.h>

#include "prueba.h"

enum { LADO = 400 };
#define CPU_MAX SEGUN_SANEADOR(3.0, 15.0, 60.0)
#define CELDA "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 /BBox [0 0 80 80] /XStep 80 /YStep 80"

/* dientes > 0: una sierra con tantos, que a cualquier altura tiene el doble de lados. Si no, un disco. */
static void figura(texto *c, int dientes) {
    if (dientes > 0) {
        poner(c, "8 8 m ");
        for (int k = 0; k <= 2 * dientes; k++) poner(c, "%.4f %d l ", 8.0 + 32.0 * k / dientes, k % 2 ? 70 : 12);
        poner(c, "72 8 l h f ");
        return;
    }
    const int lados = 40;
    for (int k = 0; k < lados; k++) {
        const double a = 6.283185307179586 * k / lados;
        poner(c, "%.4f %.4f %c ", 40.3 + 31.7 * cos(a), 39.1 + 31.7 * sin(a), k ? 'l' : 'm');
    }
    poner(c, "h f ");
}

/* Una página con un cuadro relleno con la celda 6, que tiene encima unos de otros los patrones 7, 8... Cada uno pinta la misma figura. */
static void pagina(int copias, int dientes, uint8_t *px) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 80 80] /Contents 4 0 R /Resources << /Pattern << /P 5 0 R >> >> >>");
    pdf_contenido(&p, "/Pattern cs /P scn 0 0 80 80 re f");
    texto c = {0}, r = {0};
    poner(&c, "/Pattern cs");
    for (int k = 0; k < copias; k++) {
        poner(&c, " /H%d scn 0 0 80 80 re f", k);
        poner(&r, "/H%d %d 0 R ", k, 6 + k);
    }
    pdf_flujo(&p, c.b, c.n, CELDA " /Resources << /Pattern << %s >> >>", r.b);
    for (int k = 0; k < copias; k++) {
        texto d = {0};
        poner(&d, "1 0 0 rg ");
        figura(&d, dientes);
        pdf_flujo(&p, d.b, d.n, CELDA " /Resources << >>");
        free(d.b);
    }
    free(c.b);
    free(r.b);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    bp_close(d);
    pdf_liberar(&p);
}

static void comparar(int copias, int dientes, int tope, double tope_medio) {
    static uint8_t uno[LADO * LADO * 4], varios[LADO * LADO * 4];
    pagina(1, dientes, uno);
    pagina(copias, dientes, varios);
    int peor = 0, rojos = 0;
    double suma = 0.0;
    for (int i = 1; i < LADO * LADO * 4; i += 4) { /* el verde: 0 en la figura y 255 fuera */
        const int e = uno[i] - varios[i];
        if (abs(e) > peor) peor = abs(e);
        suma += e;
        rojos += varios[i] < 128;
    }
    suma /= LADO * LADO;
    COMPROBAR(peor <= tope && fabs(suma) <= tope_medio, "%d copias, %d dientes: con una sola, hasta %d niveles y %.2f de media", copias,
              dientes, peor, suma);
    COMPROBAR(rojos > LADO * LADO / 5, "%d copias, %d dientes: solo %d píxeles rojos", copias, dientes, rojos);
}

/* En cada nivel, dos patrones distintos, uno sobre otro, y cada uno con los dos del siguiente. Al fondo, un cuadro pequeño. */
static void doblar(int niveles) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 80 80] /Contents 4 0 R /Resources << /Pattern << /A 5 0 R >> >> >>");
    pdf_contenido(&p, "/Pattern cs /A scn 0 0 80 80 re f");
    for (int k = 0; k < niveles; k++) {
        for (int j = 0; j < 2; j++) {
            const char *c = k + 1 < niveles ? "/Pattern cs /A scn 0 0 80 80 re f /B scn 0 0 80 80 re f" : "1 0 0 rg 17 51 1 1 re f";
            pdf_flujo(&p, c, strlen(c), CELDA " /Resources << /Pattern << /A %d 0 R /B %d 0 R >> >>", 7 + 2 * k, 8 + 2 * k);
        }
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[LADO * LADO * 4];
    const clock_t t = clock();
    dibujar(d, 0, LADO, LADO, 1, px);
    const double cpu = (double)(clock() - t) / CLOCKS_PER_SEC;
    int rojos = 0;
    for (int i = 0; i < LADO * LADO; i++) rojos += px[i * 4] > 250 && px[i * 4 + 1] < 5;
    COMPROBAR(rojos == 25, "%d niveles de dos patrones: %d píxeles rojos y no 25", niveles, rojos);
    COMPROBAR(cpu < CPU_MAX, "%d niveles de dos patrones: %.2f s de CPU", niveles, cpu);
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    comparar(6, 0, 48, 0.2);     /* seis caminos en cada punto */
    comparar(4, 130, 255, 2.0);  /* cuatro, con más de mil lados entre todos */
    doblar(6);
    doblar(24);
    return resultado("patron_tapados");
}
