/* SPDX-License-Identifier: AGPL-3.0-only */
/* Un recorte que se repite antes de cada línea no se vuelve a hacer (kripta_mascaras_recorte.inc, Kripta Studios). El dibujo es el
 * mismo que si cada vez el rectángulo empieza por otra esquina o va al revés, que son recortes iguales y no se reconocen: con
 * texto, rellenos que cruzan el borde del recorte, trazos, transparencia, recortes de dentro y dos rectángulos que se alternan;
 * con 1 y con 8 hilos. Y repetirlo no cuesta mucho más que ponerlo una vez. Sale con 0 si todo va bien. */
#include <time.h>

#include "prueba.h"

enum { LADO = 200, GRANDE = 1000, LINEAS = 168, MUCHAS = 3000 };

/* El rectángulo [x0, x1] x [y0, y1], desde la esquina k % 4, en un sentido o en el otro. */
static void rectangulo(texto *t, int k, double x0, double y0, double x1, double y1) {
    const double x[4] = {x0, x1, x1, x0}, y[4] = {y0, y0, y1, y1};
    for (int i = 0; i < 4; i++) {
        const int j = (k + (k / 4 % 2 ? 4 - i : i)) % 4;
        poner(t, "%.4f %.4f %c ", x[j], y[j], i ? 'l' : 'm');
    }
    poner(t, "h W%s n ", k % 3 ? "" : "*");
}

static bp_doc *abrir(pdf *p, texto *t) {
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /Font << /F << /Type /Font"
                  " /Subtype /Type1 /BaseFont /Helvetica >> >> /ExtGState << /A << /ca 0.4 /CA 0.6 >> >> >> >>", LADO, LADO);
    pdf_flujo(p, t->b, t->n, "%s", "");
    free(t->b);
    pdf_acabar(p);
    return pdf_abrir(p);
}

/* caso 0: un rectángulo; 1: dos que se alternan; 2: uno, y a veces otra vez dentro de él. */
static bp_doc *pagina(pdf *p, int caso, bool iguales) {
    texto t = {0};
    for (int i = 0; i < LINEAS; i++) {
        const double x = (i * 37) % 180 + 0.3, y = (i * 53) % 185 + 0.7;
        const int k = iguales ? 0 : i * 5 + 1;
        poner(&t, "q ");
        if (caso == 1 && i % 2) rectangulo(&t, k, 8.625, 40.3125, 190.6875, 171.4375);
        else rectangulo(&t, k, 20.3125, 15.5625, 170.6875, 181.4375);
        if (caso == 2 && i % 5 == 0) poner(&t, "q ");
        if (caso == 2 && i % 5 < 2) rectangulo(&t, k, 20.3125, 15.5625, 170.6875, 181.4375);
        switch (i % 7) {
        case 0: poner(&t, "0.%d 0.2 0.7 rg %.2f %.2f 49.4 26.3 re f ", i % 10, x, y); break;
        case 1: poner(&t, "0 g BT /F 9 Tf %.2f %.2f Td (Abc %d) Tj ET ", x, y, i); break;
        case 2: poner(&t, "/A gs 1 0 0 rg %.2f %.2f m %.2f %.2f l %.2f %.2f l h f ", x, y, x + 42, y + 5, x + 4, y + 39); break;
        case 3: poner(&t, "0 0.5 0 RG 1.7 w %.2f %.2f m %.2f %.2f l S ", x, y, x + 45, y + 11); break;
        case 4: poner(&t, "%.2f %.2f 60 40 re W n 0 0 1 rg %.2f %.2f 70 19 re f ", x, y, x - 5, y + 4); break;
        case 5: poner(&t, "0.6 g 0 0 200 200 re f 0 g BT /F 12 Tf %.2f %.2f Td (xyz) Tj ET 1 0 1 rg %.2f 0 4 200 re f ", x, y, x); break;
        default: poner(&t, "0 g BT /F 11 Tf %.2f %.2f Td (m%d) Tj ET 0 0.6 0.6 rg 0 %.2f 200 3 re f ", x, y, i, y); break;
        }
        if (caso == 2 && i % 5 == 0) poner(&t, "Q 0.2 0.8 0.1 rg %.2f %.2f 30 8 re f ", y, x);
        poner(&t, "Q\n");
    }
    return abrir(p, &t);
}

static double cpu(bool cada_vez) {
    texto t = {0};
    pdf p = {0};
    if (!cada_vez) rectangulo(&t, 0, 20.3125, 15.5625, 170.6875, 181.4375);
    for (int i = 0; i < MUCHAS; i++) {
        poner(&t, "q ");
        if (cada_vez) rectangulo(&t, 0, 20.3125, 15.5625, 170.6875, 181.4375);
        poner(&t, "0 g BT /F 5 Tf %d %d Td (ab) Tj ET Q\n", 25 + (i * 37) % 130, 20 + (i * 53) % 150);
    }
    bp_doc *d = abrir(&p, &t);
    uint8_t *px = (uint8_t *)malloc((size_t)GRANDE * GRANDE * 4u);
    if (!px) exit(2);
    double menos = 1e9;
    for (int i = 0; i < 3; i++) {
        const clock_t antes = clock();
        dibujar(d, 0, GRANDE, GRANDE, 1, px);
        const double s = (double)(clock() - antes) / CLOCKS_PER_SEC;
        if (s < menos) menos = s;
    }
    free(px);
    bp_close(d);
    pdf_liberar(&p);
    return menos;
}

int main(void) {
    static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];
    for (int caso = 0; caso < 3; caso++) {
        pdf p = {0}, q = {0};
        bp_doc *d = pagina(&p, caso, true), *e = pagina(&q, caso, false);
        dibujar_igual(d, 0, LADO, una);
        dibujar_igual(e, 0, LADO, otra);
        int distintos = 0;
        for (size_t i = 0; i < sizeof(una); i += 4) distintos += memcmp(una + i, otra + i, 4) != 0;
        COMPROBAR(distintos == 0, "caso %d: %d píxeles cambian al repetir el recorte tal cual", caso, distintos);
        bp_close(d);
        bp_close(e);
        pdf_liberar(&p);
        pdf_liberar(&q);
    }
    const double suelto = cpu(false), repetido = cpu(true);
    COMPROBAR(repetido < 4.0 * suelto + 0.01, "%.1f ms de CPU con el recorte en cada línea y %.1f con uno", 1000.0 * repetido, 1000.0 * suelto);
    return resultado("recorte_repetido");
}
