/* SPDX-License-Identifier: AGPL-3.0-only */
/* Rellenos muy densos en una página (Kripta Studios): los del contenido de la página llevan más líneas por fila mientras les llega el
 * cupo de la página (bp_paint_fill), y los de un formulario no. Seis haces iguales de agujas y barras finas,
 * uno al lado de otro, con cupo para dos y medio. A cuáles les llega no depende de los hilos, de las páginas anteriores, de lo guardado,
 * de la memoria (con poca, la página se dibuja por bandas) ni de la ventana, aunque los primeros, o parte de su trazado, no se
 * vean en ella. Sale con 0 si todo va bien. */
#define HAZ (64.0 * 6 * 9000)  /* lo que gasta un haz: 64 líneas de cada una de las 6 filas, y 9000 agujas */
#include "prueba.h"
#include "contenido/bp_render.c"

enum { AGUJAS = 9000, POCAS = 4200, HACES = 6, L = 16, W = HACES * L, H = 6, ALTA = 512 };

/* La mayor diferencia, en niveles, entre dos zonas de n x H píxeles. */
static int diferencia(const uint8_t *a, int pa, const uint8_t *b, int pb, int n) {
    int d = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < 4 * n; x++) {
            const int e = abs(a[4 * pa * y + x] - b[4 * pb * y + x]);
            if (e > d) d = e;
        }
    return d;
}

/* La mayor diferencia entre la página pag y sus ventanas: n de L píxeles, o sus dos mitades de arriba y abajo en los L primeros. */
static int en_ventanas(bp_doc *d, int pag, int n, bool mitades) {
    static uint8_t toda[W * H * 4], v[W * H * 4];
    dibujar(d, pag, W, H, 2, toda);
    int peor = 0;
    for (int i = 0; i < (mitades ? 2 : n); i++) {
        bp_render_opts o = {.num_threads = 2, .use_viewport = 1, .vx0 = (double)i * L / W, .vy0 = 0, .vx1 = (double)(i + 1) * L / W, .vy1 = 1};
        if (mitades) o.vx0 = 0, o.vx1 = (double)L / W, o.vy0 = i / 2., o.vy1 = (i + 1) / 2.;
        const int alto = mitades ? H / 2 : H;
        COMPROBAR(bp_render_page(d, pag, L, alto, &o, v) == 0, "la ventana %d no se dibuja", i);
        for (int y = 0; y < alto; y++)
            for (int x = 0; x < 4 * L; x++) {
                const int e = abs(v[4 * L * y + x] - toda[mitades ? 4 * W * (i * alto + y) + x : 4 * (W * y + i * L) + x]);
                if (e > peor) peor = e;
            }
    }
    return peor;
}

/* Trazados que pasan por muy poco del límite, o caen justo en él, delante de tres haces: la página y sus ventanas deciden lo mismo. */
static void limites(const texto *haz) {
    enum { ARCOS = 24, JUSTOS = 12 };
    pdf p = {0};
    pdf_objeto(&p, "<</Type/Catalog/Pages 2 0 R>>");
    texto hijos = {0};
    for (int i = 0; i < ARCOS + JUSTOS; i++) poner(&hijos, "%d 0 R ", 4 + 2 * i);
    pdf_objeto(&p, "<</Type/Pages/Count %d/Kids[%s]/MediaBox[0 0 %d %d]>>", ARCOS + JUSTOS, hijos.b, W, H);
    free(hijos.b);
    pdf_flujo(&p, haz->b, haz->n, "%s", ""); /* 3 */
    for (int k = 0; k < ARCOS; k++) {
        /* Arcos con los extremos dentro de la página, que sus vértices no miden igual que la curva; en los dos últimos, con menos puntos
         * en la ventana que aristas pide el límite. */
        const bool pocos = k >= ARCOS - 2;
        const int n = pocos ? 2150 + 400 * (k - ARCOS + 2) : 2700 + 5 * k;
        const double a = pocos ? -1 : 1, b = pocos ? 9 : 7;
        texto t = {0};
        for (int i = 0; i < n; i++) {
            const double x = 5 * L + 4 + 4.0 * i / n;
            poner(&t, "%.5f %g m %.5f %g %.5f %g %.5f %g c %.5f %g %.5f %g %.5f %g c h\n", x, a, x + 1, b, x + 6, b, x + 7, a, x + 6, b + .0003, x + 1, b + .0003, x, a);
        }
        poner(&t, "f\n");
        pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents[%d 0 R 3 0 R 3 0 R 3 0 R]>>", 5 + 2 * k);
        pdf_flujo(&p, t.b, t.n, "%s", "");
        free(t.b);
    }
    for (int k = 0; k < JUSTOS; k++) {
        /* 8192 aristas por fila, ni una más: agujas de 4 de alto, una de 2,8 y las barras de ,1 que ocho subfilas no ven. */
        const double y = 1 + .07 * k;
        texto t = {0};
        for (int i = 0; i < 6144; i++) {
            const double x = .5 + 15.0 * i / 6144;
            poner(&t, "%.5f %.2f m %.5f %.2f l %.5f %.2f l h\n", x, y, x, y + (i ? 4 : 2.8), x + .0002, y + (i ? 4 : 2.8));
        }
        for (int i = 0; i < 2 * H; i++)
            poner(&t, ".5 %d.45 m .5 %d.55 l 15.5 %d.55 l 15.5 %d.45 l h\n", i / 2, i / 2, i / 2, i / 2);
        poner(&t, "f\n");
        pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents %d 0 R>>", 5 + 2 * (ARCOS + k));
        pdf_flujo(&p, t.b, t.n, "%s", "");
        free(t.b);
    }
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    bp_densos_pagina = 2.6 * HAZ;
    for (int k = 0; k < ARCOS; k++) {
        const int e = en_ventanas(d, k, 3, false);
        COMPROBAR(e <= 1, "arcos %d: las ventanas difieren de la página en %d niveles", k, e);
    }
    for (int k = 0; k < JUSTOS; k++) {
        static uint8_t con[W * H * 4], sin[W * H * 4];
        bp_densos_pagina = 0;
        dibujar(d, ARCOS + k, W, H, 2, sin);
        for (int cupo = 0; cupo < 2; cupo++) { /* de sobra, y el justo para 16 líneas */
            bp_densos_pagina = cupo ? 16.0 * 4096 * H : 2.6 * HAZ;
            dibujar(d, ARCOS + k, W, H, 2, con);
            COMPROBAR(diferencia(con, W, sin, W, L) >= 6, "justo %d, cupo %d: no lleva más líneas", k, cupo);
            const int e = en_ventanas(d, ARCOS + k, 1, true);
            COMPROBAR(e <= 1, "justo %d, cupo %d: las mitades difieren de la página en %d niveles", k, cupo, e);
        }
    }
    bp_close(d);
    pdf_liberar(&p);
}

/* Con un contenido muy grande y cuatro hilos o más, los rellenos se reparten por franjas: uno denso de un solo trayecto sale como con uno. */
static void contenido_grande(void) {
    enum { LADO = 192, PUNTOS = 12000 };
    texto largo = {0};
    for (int i = 0; i < 17 << 14; i++) poner(&largo, "%%%062d\n", i);
    uint32_t azar = 20261228;
    for (int k = 0; k < 3; k++) {
        poner(&largo, "%d 0 0 rg 10 %d 60 40 re f 0 g\n", k & 1, 20 + 50 * k);
        for (int i = 0; i < PUNTOS; i++) {
            azar = azar * 1664525u + 1013904223u;
            poner(&largo, "%.4f %d %c\n", 4 + 60 * k + 56.0 * (azar >> 8) / 16777216.0, i & 1 ? 193 : -1, i ? 'l' : 'm');
        }
        poner(&largo, k == 1 ? "h f*\n" : "h f\n");
    }
    texto z = zlib_sin_comprimir(largo.b, largo.n);
    pdf p = {0};
    pdf_objeto(&p, "<</Type/Catalog/Pages 2 0 R>>");
    pdf_objeto(&p, "<</Type/Pages/Count 1/Kids[3 0 R]/MediaBox[0 0 %d %d]>>", LADO, LADO);
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents 4 0 R>>");
    pdf_flujo(&p, z.b, z.n, "%s", "/Filter/FlateDecode");
    pdf_acabar(&p);
    free(largo.b);
    free(z.b);
    bp_doc *d = pdf_abrir(&p);
    static uint8_t px[2][LADO * LADO * 4];
    dibujar(d, 0, LADO, LADO, 1, px[0]);
    for (int hilos = 2; hilos <= 8; hilos *= 2) {
        dibujar(d, 0, LADO, LADO, hilos, px[1]);
        COMPROBAR(!memcmp(px[0], px[1], sizeof(px[0])), "el contenido grande cambia con %d hilos", hilos);
    }
    bp_close(d);
    pdf_liberar(&p);
}

int main(void) {
    contenido_grande(); /* con el cupo de siempre */
    bp_densos_pagina = 2.6 * HAZ;
    texto haz = {0}, cajas = {0}, justo = {0};
    uint32_t azar = 20261225;
    for (int i = 0; i < AGUJAS; i++) {
        if (i == POCAS) anadir(&justo, haz.b, haz.n);
        double x[2];
        for (int k = 0; k < 2; k++) {
            azar = azar * 1664525u + 1013904223u;
            x[k] = 0.5 + 15.0 * (azar >> 8) / 16777216.0;
        }
        poner(&haz, "%.5f -1 m %.5f 7 l %.5f 7 l h\n", x[0], x[1], x[1] + 0.0002);
    }
    for (int y = 0; y < H; y++) /* entre dos de las ocho subfilas de siempre, que no las ven */
        for (int k = 0; k < 2; k++)
            poner(k ? &justo : &haz, "0.5 %d.45 m 0.5 %d.55 l 15.5 %d.55 l 15.5 %d.45 l h\n", y, y, y, y);
    /* Otras tantas agujas a la derecha, con re de ancho negativo o de cuatro vértices, que giran como las demás. El intérprete no
     * las añade al trazado si no se ven. */
    for (int i = 0; i < AGUJAS; i++) {
        const double x = 5.0 * L + 15.0 * i / AGUJAS;
        if (i % 2) poner(&cajas, "%.5f -1 -.0002 8 re\n", x);
        else poner(&cajas, "%.5f -1 m %.5f 7 l %.5f 7 l %.5f -1 l h\n", x - .0002, x - .0002, x, x);
    }
    /* Uno con la densidad justa: 4200 y 400 de ellas. */
    anadir(&justo, cajas.b, cajas.n * 400 / AGUJAS);
    while (justo.b[justo.n - 1] != '\n') justo.n--;
    poner(&justo, "f\n");
    texto mixto = {0};
    anadir(&mixto, cajas.b, cajas.n);
    poner(&mixto, "h 1 0 0 1 0 0 cm\n"); /* solo con rectángulos no cuentan, vayan o no en un lote */
    anadir(&mixto, cajas.b, cajas.n);
    poner(&mixto, "f\n");
    for (int i = 0; i < 2; i++) {
        anadir(&mixto, cajas.b, cajas.n); /* se vean o no, ni pasan al trazado siguiente; tampoco con un triángulo y una curva recta */
        poner(&mixto, i ? "-16 -3 m -15.5 -3 l -15.8 -2 l h -16 -3 -16 -2.5 -16 -2.5 c h f\n" : "1 -3 .1 .1 re f\n");
        anadir(&mixto, haz.b, haz.n);
        anadir(&mixto, cajas.b, cajas.n);
        poner(&mixto, "f 1 0 0 1 %d 0 cm\n", L);
    }
    /* Con un polígono de 16 vértices, que el intérprete puede pintar aparte, no cuentan; con una curva sí, aunque fuera de la
     * vista quede en menos puntos. */
    texto curvas = {0};
    anadir(&curvas, cajas.b, cajas.n);
    for (int i = 0; i < 16; i++) poner(&curvas, "%.4f %.4f %c\n", 88 + 2 * cos(i * M_PI / 8), 3 + 2 * sin(i * M_PI / 8), i ? 'l' : 'm');
    poner(&curvas, "h f 87 2 1 1 re f\n");
    anadir(&curvas, cajas.b, cajas.n);
    poner(&curvas, "87.9 0 m 88 0 l 90 0 91 1 91 3 c 91 5 90 6 88 6 c 86 6 85 5 85 3 c 85 1 86 0 87.9 0 c h f\n");
    poner(&haz, "f 1 0 0 1 %d 0 cm\n", L);
    /* Lo mismo con una pequeña detrás de una racha de piezas iguales de pequeñas, que va aparte si no hay nada más en el trazado. */
    texto racha = {0}, arcos = {0}, sigue = {0}, recta = {0};
    for (int i = 0; i < 400; i++) poner(&racha, "88 %.2f m 88.2 %.2f l 88 %.2f l h f\n", .01 * i, .01 * i, .01 * i + .2);
    anadir(&racha, cajas.b, cajas.n);
    poner(&racha, "88 1 m 88.2 1 l 88.2 1.1 88.1 1.2 88 1.2 c h f\n");
    /* Y con un haz de arcos finos, que fuera de la vista quedan en su cuerda. */
    for (int i = 0; i < AGUJAS / 2; i++) {
        const double x = 5 * L + 4 + 8.0 * i / AGUJAS;
        poner(&arcos, "%.5f -1 m %.5f 9 %.5f 9 %.5f -1 c %.5f 9.0003 %.5f 9.0003 %.5f -1 c h\n", x, x + 1, x + 6, x + 7, x + 6, x + 1, x);
    }
    poner(&arcos, "f\n");
    /* Con una curva recta detrás de un rectángulo del lote, que no pasa a ser un `l`. */
    anadir(&recta, cajas.b, cajas.n);
    poner(&recta, "88 2 1 1 re 88 2 88 2.8 88 2.8 c 88.5 3 l h f\n");
    /* Tramos que siguen desde el punto que deja un rectángulo, se vea o no: `re`, con alto negativo tras otro trazado, y de
     * cuatro vértices. El último empieza en su `m`, que quita otro anterior. */
    poner(&sigue, "1 0 0 rg 88 1 2 1 re 8 1 l 8 2 l h f 0 1 0 rg 1 1 m 2 1 l 2 2 l h 90 4 -2 -1 re 60 4 30 3 6 3 c 6 4 l h f\n"
                  "0 0 1 rg 90 5 m 90 4 l 88 4 l 88 5 l h 9 4 l 9 5 l h f 0 g 1 4 m 2 4 l 2 5 l h 9 2 m 88 1 1 1 re 3 3 m 3 5 l 5 5 l h f\n"
                  "1 0 1 rg 1 1 1 1 re 90 5 2 -1 re h 8 3 l 2 5 l h f\n"
                  "0 1 1 rg 1 0 m 2 0 l 2 1 l h 1 0 m 2 0 l 2 1 l h 92 5 -2 -1 re 13 0 l 12 2 l h f\n"
                  ".5 w 10 1 m 14 1 l 14 4 l 90 5 2 1 re h S\n");
    for (int i = 0; i < 3; i++) {
        anadir(&curvas, haz.b, haz.n);
        anadir(&racha, haz.b, haz.n);
        anadir(&arcos, haz.b, haz.n);
        anadir(&recta, haz.b, haz.n);
    }
    anadir(&mixto, haz.b, haz.n);
    pdf p = {0};
    pdf_objeto(&p, "<</Type/Catalog/Pages 2 0 R>>"); /* 1 */
    pdf_objeto(&p, "<</Type/Pages/Count 16/Kids[3 0 R 4 0 R 5 0 R 9 0 R 12 0 R 13 0 R 15 0 R 17 0 R 19 0 R 21 0 R 23 0 R 25 0 R 26 0 R 27 0 R 30 0 R 32 0 R]/MediaBox[0 0 %d %d]/Resources<</XObject<</F 7 0 R>>>>>>", W, H); /* 2 */
    /* Los haces en la página, los mismos en un formulario, y uno solo. */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents[6 0 R 6 0 R 6 0 R 6 0 R 6 0 R 6 0 R]>>"); /* 3 */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents 8 0 R>>"); /* 4 */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents 6 0 R>>"); /* 5 */
    pdf_flujo(&p, haz.b, haz.n, "%s", ""); /* 6 */
    pdf_flujo(&p, haz.b, haz.n, "%s", "/Type/XObject/Subtype/Form/BBox[0 -1 16 7]"); /* 7 */
    texto c = {0};
    for (int i = 0; i < HACES; i++) poner(&c, "/F Do 1 0 0 1 %d 0 cm\n", L);
    pdf_contenido(&p, c.b); /* 8 */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents 10 0 R>>"); /* 9 */
    pdf_flujo(&p, mixto.b, mixto.n, "%s", ""); /* 10 */
    /* Dos haces en una página alta, estirados. */
    pdf_contenido(&p, "1 0 0 64 0 64 cm\n"); /* 11 */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/MediaBox[0 0 %d %d]/Contents[11 0 R 6 0 R 6 0 R]>>", W, ALTA); /* 12 */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents 14 0 R>>"); /* 13 */
    pdf_flujo(&p, justo.b, justo.n, "%s", ""); /* 14 */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents 16 0 R>>"); /* 15 */
    pdf_flujo(&p, curvas.b, curvas.n, "%s", ""); /* 16 */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents 18 0 R>>"); /* 17 */
    pdf_flujo(&p, racha.b, racha.n, "%s", ""); /* 18 */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents 20 0 R>>"); /* 19 */
    pdf_flujo(&p, arcos.b, arcos.n, "%s", ""); /* 20 */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents 22 0 R>>"); /* 21 */
    pdf_contenido(&p, sigue.b); /* 22 */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents 24 0 R>>"); /* 23 */
    pdf_flujo(&p, recta.b, recta.n, "%s", ""); /* 24 */
    /* Dos de las anteriores (y la 32) detrás de un comentario tan largo que el contenido se lee por trozos. */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents[29 0 R 10 0 R]>>"); /* 25 */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents[29 0 R 22 0 R]>>"); /* 26 */
    /* Dos haces detrás de otros dos con la regla par-impar, que no gastan. */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents[28 0 R 28 0 R 6 0 R 6 0 R]>>"); /* 27 */
    const char *f = strstr(haz.b, "f 1 0 0 1");
    texto par = {0};
    anadir(&par, haz.b, (size_t)(f - haz.b));
    poner(&par, "f* 1 0 0 1 %d 0 cm\n", L);
    pdf_flujo(&p, par.b, par.n, "%s", ""); /* 28 */
    free(par.b);
    texto largo = {0};
    for (int i = 0; i < 40000; i++) poner(&largo, "%%%063d\n", i);
    texto z1 = zlib_sin_comprimir(largo.b, largo.n);
    pdf_flujo(&p, z1.b, z1.n, "%s", "/Filter/FlateDecode"); /* 29 */
    free(largo.b);
    free(z1.b);
    /* Dos haces detrás de un formulario, que no gasta. */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents[31 0 R 6 0 R 6 0 R]>>"); /* 30 */
    pdf_contenido(&p, "/F Do 1 0 0 1 16 0 cm\n"); /* 31 */
    pdf_objeto(&p, "<</Type/Page/Parent 2 0 R/Contents[29 0 R 16 0 R]>>"); /* 32 */
    pdf_acabar(&p);

    static uint8_t px[4][W * H * 4], forma[W * H * 4], solo[W * H * 4], v[W * H * 4];
    static const int hilos[4] = {1, 2, 8, 4};
    bp_doc *d = pdf_abrir(&p);
    dibujar(d, 14, W, H, 2, v); /* antes de que el formulario esté guardado */
    const int tras_forma = diferencia(v + 4 * L, W, v + 4 * 2 * L, W, L);
    COMPROBAR(tras_forma <= 1, "un formulario gasta cupo: los haces de detrás difieren en %d niveles", tras_forma);
    for (int i = 0; i < 4; i++) {
        if (i == 3) { /* con otras páginas antes */
            dibujar(d, 1, W, H, 8, forma);
            dibujar(d, 2, W, H, 8, solo);
        }
        dibujar(d, 0, W, H, hilos[i], px[i]);
        COMPROBAR(!memcmp(px[0], px[i], sizeof(px[0])), "la página cambia con %d hilos", hilos[i]);
    }
    /* A los dos primeros les llega entero, al tercero en parte y a los demás no. */
    const uint8_t *z = px[0];
    const int iguales = diferencia(z, W, z + 4 * L, W, L), tercero = diferencia(z, W, z + 4 * 2 * L, W, L),
              sin = diferencia(z, W, z + 4 * 3 * L, W, L), ultimos = diferencia(z + 4 * 3 * L, W, z + 4 * 5 * L, W, L);
    COMPROBAR(iguales <= 1, "los dos primeros haces difieren en %d niveles", iguales);
    COMPROBAR(tercero > 0 && tercero < sin, "el tercer haz difiere del primero en %d niveles, y el cuarto en %d", tercero, sin);
    COMPROBAR(sin >= 6, "con cupo y sin él solo hay %d niveles de diferencia", sin);
    COMPROBAR(ultimos <= 1, "los haces sin cupo difieren en %d niveles", ultimos);
    COMPROBAR(diferencia(z, W, solo, W, L) == 0, "un haz solo no sale como el primero");
    dibujar(d, 1, W, H, 1, v);
    COMPROBAR(!memcmp(forma, v, sizeof(v)), "la página del formulario cambia con 1 y 8 hilos");
    for (int i = 1; i < HACES; i++)
        COMPROBAR(diferencia(forma + 4 * i * L, W, forma, W, L) == 0, "el haz %d del formulario no sale como el primero", i);
    /* Ventanas: cada haz por separado, y los tres últimos. */
    for (int i = 0; i <= HACES; i++) {
        const int x0 = i < HACES ? i * L : 3 * L, n = i < HACES ? L : 3 * L;
        const bp_render_opts o = {.num_threads = 3, .use_viewport = 1, .vx0 = (double)x0 / W, .vy0 = 0, .vx1 = (double)(x0 + n) / W, .vy1 = 1};
        COMPROBAR(bp_render_page(d, 0, n, H, &o, v) == 0, "la ventana %d no se dibuja", i);
        const int e = diferencia(v, n, z + 4 * x0, W, n);
        COMPROBAR(e <= 1, "la ventana %d difiere de la página en %d niveles", i, e);
    }
    /* Los dos primeros haces con las agujas que se dejan fuera en sus ventanas: gastan lo mismo y llevan lo mismo. */
    for (int pag = 3; pag <= 11; pag += 8) {
        dibujar(d, pag, W, H, 4, px[0]);
        COMPROBAR(diferencia(z, W, solo, W, L) == 0 && diferencia(z + 4 * L, W, z, W, L) > 1 &&
                  diferencia(z + 4 * 2 * L, W, z, W, L) > 1, "página %d: las agujas de la derecha no gastan cupo", pag);
        for (int i = 0; i < 3; i++) {
            const bp_render_opts o = {.num_threads = 4, .use_viewport = 1, .vx0 = (double)i * L / W, .vy0 = 0, .vx1 = (double)(i + 1) * L / W, .vy1 = 1};
            COMPROBAR(bp_render_page(d, pag, L, H, &o, v) == 0, "la ventana %d no se dibuja", i);
            const int e = diferencia(v, L, z + 4 * i * L, W, L);
            COMPROBAR(e <= 1, "página %d: con lo de la derecha fuera, la ventana %d difiere de la página en %d niveles", pag, i, e);
        }
    }
    /* Lo que lleva curvas gasta lo mismo en la vista y fuera de ella. La curva de la 10 es recta, un `l`: con ella y rectángulos no cuenta. */
    static const int con_curvas[] = {6, 7, 8, 10, 15};
    for (int k = 0; k < 5; k++) {
        const int pag = con_curvas[k];
        dibujar(d, pag, W, H, 4, px[0]);
        COMPROBAR(diferencia(z, W, solo, W, L) == 0 && (diferencia(z + 4 * L, W, z, W, L) > 1) == (pag != 10) &&
                  diferencia(z + 4 * 2 * L, W, z, W, L) > 1, "página %d: lo que lleva una curva no gasta el cupo que debe", pag);
        for (int i = 0; i < 3; i++) {
            const bp_render_opts o = {.num_threads = 4, .use_viewport = 1, .vx0 = (double)i * L / W, .vy0 = 0, .vx1 = (double)(i + 1) * L / W, .vy1 = 1};
            COMPROBAR(bp_render_page(d, pag, L, H, &o, v) == 0, "la ventana %d no se dibuja", i);
            const int e = diferencia(v, L, z + 4 * i * L, W, L);
            COMPROBAR(e <= 1, "página %d: con curvas fuera, la ventana %d difiere de la página en %d niveles", pag, i, e);
        }
    }
    for (int k = 0; k < 2 * HACES; k++) {
        const int pag = k < HACES ? 9 : 12, i = k % HACES;
        if (i == 0) dibujar(d, pag, W, H, 4, px[0]);
        const bp_render_opts o = {.num_threads = 4, .use_viewport = 1, .vx0 = (double)i * L / W, .vy0 = 0, .vx1 = (double)(i + 1) * L / W, .vy1 = 1};
        COMPROBAR(bp_render_page(d, pag, L, H, &o, v) == 0, "la ventana %d no se dibuja", i);
        const int e = diferencia(v, L, z + 4 * i * L, W, L);
        COMPROBAR(e <= 1, "página %d: tras un rectángulo que no se ve, la ventana %d difiere de la página en %d niveles", pag, i, e);
    }
    dibujar(d, 13, W, H, 2, px[0]);
    const int tras_par = diferencia(z + 4 * 2 * L, W, z + 4 * 3 * L, W, L);
    COMPROBAR(tras_par <= 1, "la regla par-impar gasta cupo: los haces de detrás difieren en %d niveles", tras_par);
    /* Y con la densidad justa, en las tres últimas filas: la caja del trazado es la misma. */
    dibujar(d, 5, W, H, 2, px[0]);
    COMPROBAR(diferencia(z, W, solo, W, L) < sin, "el haz justo no lleva más subfilas");
    const bp_render_opts mitad = {.num_threads = 3, .use_viewport = 1, .vx0 = 0, .vy0 = .5, .vx1 = (double)L / W, .vy1 = 1};
    memcpy(v, z, sizeof(v)); /* las otras filas, que diferencia también mira */
    static uint8_t tres[L * H / 2 * 4];
    COMPROBAR(bp_render_page(d, 5, L, H / 2, &mitad, tres) == 0, "la media ventana no se dibuja");
    for (int y = 0; y < H / 2; y++) memcpy(v + 4 * W * (H / 2 + y), tres + 4 * L * y, 4 * L);
    const int justa = diferencia(v, W, z, W, L);
    COMPROBAR(justa <= 1, "con la densidad justa, la media ventana difiere de la página en %d niveles", justa);
    /* Con poca memoria, la página se interpreta una vez por banda, y en todas le llega al primero y no al segundo. */
    bp_densos_pagina = 1.2 * 64 * HAZ;
    static uint8_t alta[2][W * ALTA * 4];
    dibujar(d, 4, W, ALTA, 2, alta[0]);
    COMPROBAR(diferencia(alta[0], W, alta[0] + 4 * L, W, L) > 1, "en la página alta les llega a los dos haces");
    d->mem_budget_bytes = 30u << 20;
    dibujar(d, 4, W, ALTA, 2, alta[1]);
    int bandas = 0;
    for (int y = 0; y < ALTA; y += H) {
        const int f = y < ALTA - H ? y : ALTA - H, e = diferencia(alta[0] + 4 * W * f, W, alta[1] + 4 * W * f, W, W);
        bandas = e > bandas ? e : bandas;
    }
    COMPROBAR(bandas <= 1, "con poca memoria la página cambia en %d niveles", bandas);
    bp_close(d);
    pdf_liberar(&p);
    limites(&haz);
    free(haz.b);
    free(cajas.b);
    free(mixto.b);
    free(justo.b);
    free(curvas.b);
    free(racha.b);
    free(arcos.b);
    free(sigue.b);
    free(recta.b);
    free(c.b);
    return resultado("rellenos_densos");
}
