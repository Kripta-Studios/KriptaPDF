/* SPDX-License-Identifier: AGPL-3.0-only */
/* Los cuartos de una página con mosaicos dentro de mosaicos, pedidos por ventana, salen como en la página entera (ISO 32000-1, 8.7.3: el
 * dibujo de un patrón depende de la página y no de qué parte se mire). Lo que decide cómo se pinta (por áreas o por muestras, qué celda se
 * repite, con qué superficie) tiene que salir de la página:
 *   - una celda de polígonos con huecos, en la que las dos maneras de pintarla no dan lo mismo;
 *   - una celda mayor que la página, que solo se pinta en parte y lleva dentro otras con muchas figuras;
 *   - otra menor que la página, que se repite en ella, y mayor que la ventana;
 *   - una celda recortada a su /BBox, con cientos de rellenos del mismo patrón uno sobre otro: si cada uno cubre algo más o algo menos el
 *     borde de una figura, al juntarse se nota mucho;
 *   - un rectángulo del que un recorte que no lo es solo deja vivo un rombo: su caja en la página es la del rombo. */
#include "prueba.h"

enum { LADO = 200, DESDE = 5 };
#define CELDA "/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1"
#define H "/Pattern cs /H scn "
#define TODA "/Pattern cs /P scn 0 0 200 200 re f"

static unsigned azar;
static int al(int n) { /* de 0 a n - 1, siempre los mismos */
    azar = azar * 1103515245u + 12345u;
    return (int)((azar >> 16) % (unsigned)n);
}

/* Las tres celdas de una página: la de la página usa la segunda, y esta, la tercera. */
static void celdas(pdf *p, int yo, const char *zona, const char *const c[3], const int lado[3], const char *paso, const char *m1, const char *m2) {
    const char *const matriz[3] = {"1 0 0 1 0 0", m1, m2};
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /Pattern << /P %d 0 R >> >> >>",
               LADO, LADO, yo + 1, yo + 2);
    pdf_contenido(p, zona);
    for (int i = 0; i < 3; i++) {
        pdf_flujo(p, c[i], strlen(c[i]), CELDA " /BBox [0 0 %d %d] /XStep %s /YStep %d /Matrix [%s] /Resources << /Pattern << /H %d 0 R >> >>",
                  lado[i], lado[i], i < 2 ? (lado[i] == 34 ? "34" : lado[i] == 90 ? "90" : lado[i] == 180 ? "180" : "400") : paso, lado[i],
                  matriz[i], yo + 3 + (i < 2 ? i : 1));
    }
}

static void figuras(texto *t, int n, int lado) {
    for (int i = 0; i < n; i++) {
        const int x = al(2 * lado / 3), y = al(2 * lado / 3), w = lado / 5 + al(4 * lado / 5), h = lado / 5 + al(4 * lado / 5);
        poner(t, H "%d %d %d %d re f ", x, y, w, h);
    }
}

/* Una figura rellena con el patrón, con la esquina a menos de n y de lados entre desde y hasta: un cuadrado girado o un rectángulo. */
static void una(texto *t, bool girado, int n, int desde, int hasta) {
    const int x = al(n), y = al(n), a = desde + al(hasta - desde), b = girado ? al(25) : desde + al(hasta - desde);
    if (girado) poner(t, H "%d %d m %d %d l %d %d l %d %d l f ", x + b, y, x + a + b, y + b, x + a, y + a + b, x, y + a);
    else poner(t, H "%d %d %d %d re f ", x, y, a, b);
}

/* La página i de d, de lado x lado píxeles, contra sus n x n ventanas. */
static void comparar(bp_doc *d, int i, int lado, int n) {
    const int parte = lado / n;
    uint8_t *px = (uint8_t *)malloc((size_t)lado * (size_t)lado * 4u), *trozo = (uint8_t *)malloc((size_t)parte * (size_t)parte * 4u);
    dibujar_hilos(d, i, lado, px);
    for (int v = 0; v < n * n; v++) {
        const int x0 = v % n * parte, y0 = v / n * parte;
        bp_render_opts o = {0};
        o.num_threads = v % 4 + 1;
        o.use_viewport = 1;
        o.vx0 = (double)(v % n) / n;
        o.vy0 = (double)(v / n) / n;
        o.vx1 = o.vx0 + 1.0 / n;
        o.vy1 = o.vy0 + 1.0 / n;
        COMPROBAR(bp_render_page(d, i, parte, parte, &o, trozo) == 0, "página %d, ventana %d: no se dibuja", i + 1, v);
        int mayor = 0, cuantos = 0;
        for (int y = 0; y < parte; y++) {
            const uint8_t *a = trozo + y * parte * 4, *b = px + ((y0 + y) * lado + x0) * 4;
            for (int k = 0; k < parte * 4; k++) {
                const int e = abs((int)a[k] - (int)b[k]);
                cuantos += e > 1;
                if (e > mayor) mayor = e;
            }
        }
        COMPROBAR(mayor <= 1, "página %d, ventana %d de %d: %d valores distintos de los de la página, hasta %d niveles", i + 1, v, n * n, cuantos,
                  mayor);
    }
    free(px);
    free(trozo);
}

int main(void) {
    enum { GRANDES = 16, ENCIMA = 6, PAGINAS = 2 + GRANDES + ENCIMA };
    pdf p = {0};
    pdf_arbol(&p, PAGINAS, 3, DESDE);
    const char *const huecos[3] = {H "11 25 m 19 9 l 8 9 l f " H "5 16 m 16 31 l 19 25 l f .4 0 0 rg 17 2 10 19 re f",
                                   H "7 21 m 33 13 l 9 11 l 14 26 l 9 22 l f .8 .2 .6 rg 0 5 m 26 3 l 1 7 l 8 11 l f",
                                   ".8 .3 0 rg 8 1 5 10 re f"};
    celdas(&p, 3, TODA, huecos, (const int[3]){34, 34, 20}, "22.6", "1 0 0 1 0 0", ".9 .3 -.3 .9 0 3");
    for (int i = 0; i < GRANDES; i++) {
        texto fuera = {0}, medio = {0};
        azar = (unsigned)i + 1u;
        const int lado = i % 2 ? 180 : 400;
        figuras(&fuera, 6, lado == 180 ? 180 : 200);
        figuras(&medio, i % 4 < 2 ? 40 : 200, 90);
        poner(&medio, ".1 .6 .3 rg 20 30 30 25 re f");
        const char *const c[3] = {fuera.b, medio.b, ".4 .7 .5 rg 6 2 15 8 re f .5 .8 .9 rg 2 18 22 7 re f"};
        celdas(&p, 3 + DESDE * (i + 1), TODA, c, (const int[3]){lado, 90, 30}, "33", ".9 .3 -.3 .9 4 3", "1.1 0 0 .8 4 2");
        free(fuera.b);
        free(medio.b);
    }
    for (int i = 0; i < ENCIMA; i++) {
        texto fuera = {0}, medio = {0}, hoja = {0};
        azar = (unsigned)i + 101u;
        for (int k = 0; k < 5; k++) una(&fuera, k % 2 == 0, 110, 30, 100);
        poner(&medio, "1 1 1 rg 0 0 180 180 re f ");
        for (int k = 0; k < 400; k++) una(&medio, al(5) < 2, 120, 20, 90);
        poner(&hoja, "0 0 0 rg %d.37 5.55 m 44.36 %d.48 l 15.42 41.96 l 7.95 %d.02 l f", 33 + al(6), 31 + al(6), 10 + al(6));
        const char *const c[3] = {fuera.b, medio.b, hoja.b};
        celdas(&p, 3 + DESDE * (1 + GRANDES + i), "/Pattern cs /P scn 100 100 m 190 100 l 100 190 l 10 100 l f", c, (const int[3]){180, 180, 60}, "60", ".9 .31 -.29 .9 -2.93 3.17", "1 0 0 1 0 0");
        free(fuera.b);
        free(medio.b);
        free(hoja.b);
    }
    const int rombo = 3 + DESDE * (PAGINAS - 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents %d 0 R /Resources << /Pattern << /P %d 0 R >> >> >>", LADO, LADO,
               rombo + 1, rombo + 2);
    pdf_contenido(&p, "28.65 100 m 100 28.65 l 171.35 100 l 100 171.35 l h W n " TODA);
    const char *const trazo = H "8.628 8.799 m 2.737 4.929 l 6.668 2.386 l 8.788 2.874 l h f", *const caja = ".12 .94 .2 rg .2 1.8 1.9 1.5 re f";
    pdf_flujo(&p, trazo, strlen(trazo), CELDA " /BBox [0 0 10.2 10.2] /XStep 10.2 /YStep 10.2 /Matrix [1.2452 -.1986 .1665 1.044 5.72 -4.08]"
              " /Resources << /Pattern << /H %d 0 R >> >>", rombo + 3);
    pdf_flujo(&p, caja, strlen(caja), CELDA " /BBox [0 0 6 6] /XStep 4.8 /YStep 6 /Matrix [1.1031 0 0 1.3683 -.43 7.28] /Resources << >>");
    pdf_objeto(&p, "null");
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    for (int i = 0; i < PAGINAS; i++) {
        const bool encima = i > GRANDES;
        comparar(d, i, encima ? 2 * LADO : LADO, encima ? 4 : 2);
    }
    bp_close(d);
    pdf_liberar(&p);
    return resultado("patron_ventana");
}
