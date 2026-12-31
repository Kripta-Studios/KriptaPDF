/* SPDX-License-Identifier: AGPL-3.0-only */
/* Rayas rellenas pegadas al borde de un recorte rectangular (Kripta Studios; bp_cajas_de_orilla): el marco de una tabla recortada a su caja.
 * El recorte corta por áreas hasta que algo que no es un relleno liso escribe su máscara, y en ella no están los píxeles que cubre a menos de
 * medias: la raya de arriba desaparecía si antes había un punto, un trazo, una foto u otro recorte. Tiene que verse lo que cae dentro
 * (ISO 32000-1, 8.5.4), haya lo que haya antes, igual con cualquier número de hilos y por ventanas. */
#include "prueba.h"

enum { LADO = 400, TESELA = 100 };
static uint8_t px[LADO * LADO * 4], mas[LADO * LADO * 4];

static void dibuja(const char *que, const char *contenido) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /ExtGState << /G << /ca .5 >> >> >> >>", LADO, LADO);
    pdf_contenido(&p, contenido);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    for (int hilos = 2; hilos <= 8; hilos *= 2) {
        dibujar(d, 0, LADO, LADO, hilos, mas);
        COMPROBAR(memcmp(px, mas, sizeof(mas)) == 0, "%s: distinta con %d hilos", que, hilos);
    }
    comprobar_ventanas(d, 0, LADO, 37);
    for (int k = 0; k < 16; k++) { /* y por teselas */
        const int x = k % 4 * TESELA, y = k / 4 * TESELA;
        bp_render_opts o = {0};
        o.num_threads = 1;
        o.use_viewport = 1;
        o.vx0 = (double)x / LADO;
        o.vx1 = (double)(x + TESELA) / LADO;
        o.vy0 = (double)y / LADO;
        o.vy1 = (double)(y + TESELA) / LADO;
        COMPROBAR(bp_render_page(d, 0, TESELA, TESELA, &o, mas) == 0, "%s: no dibuja la tesela %d", que, k);
        int n = 0;
        for (int j = 0; j < TESELA; j++) n += memcmp(mas + 4 * j * TESELA, px + 4 * ((y + j) * LADO + x), 4 * TESELA) != 0;
        COMPROBAR(n == 0, "%s: %d filas distintas en la tesela %d", que, n, k);
    }
    bp_close(d);
    pdf_liberar(&p);
}

/* La tinta de las columnas [x0, x1) y las filas [y0, y1), en píxeles enteros. */
static double tinta(int x0, int y0, int x1, int y1) {
    long s = 0;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) s += 255 - px[4 * (y * LADO + x)];
    return s / 255.0;
}

int main(void) {
    static const char *const antes[] = {"300 200 .5 .5 re f* ", "300 200 m 310 210 l S ", "q 10 0 0 10 300 200 cm BI /W 1 /H 1 /CS /G /BPC 8 ID \x80 EI Q ",
                                        "q 300 200 10 10 re W n 300 200 10 10 re f Q "};
    static const char *const f[] = {"f", "f*"};
    char c[512], que[96];
    for (int k = 0; k < 8; k++) {
        for (int i = 0; i < 10; i++) {
            /* arriba y a la izquierda: rayas de 0,48 de las que el recorte deja ver 0,36; si el píxel del borde está vivo sale la raya entera */
            const double borde = 300 + .1 * i, izq = 50 + .1 * i;
            snprintf(c, sizeof(c), "%.2f 20 300 %.2f re W* n %s80 %.2f 200 .48 re %s %.2f 40 .48 200 re %s", izq, borde - 20, antes[k / 2],
                     borde - .36, f[k % 2], izq - .12, f[k % 2]);
            snprintf(que, sizeof(que), "%s tras «%.12s», %d décimas", f[k % 2], antes[k / 2], i);
            dibuja(que, c);
            const double arriba = tinta(100, 95, 250, 105) / 150, lado = tinta(45, 200, 55, 350) / 150;
            COMPROBAR(arriba > .22 && arriba < .55, "%s: arriba, %.3f", que, arriba);
            COMPROBAR(lado > .22 && lado < .55, "%s: a la izquierda, %.3f", que, lado);
        }
    }
    /* el marco entero en un trayecto: lo que pintaría el lote de recortes, que multiplica lo que cubren la raya y el recorte */
    for (int k = 0; k < 2; k++) {
        snprintf(c, sizeof(c), "50.3 20.7 300 279.6 re W n 300 200 m 310 210 l S 50.3 299.82 300 .48 re 50.3 20.7 300 .48 re "
                               "50.3 21.18 .48 278.64 re 349.82 21.18 .48 278.64 re %s", f[k]);
        dibuja("marco", c);
        const double t[4] = {tinta(100, 95, 250, 105) / 150, tinta(100, 375, 250, 385) / 150, tinta(45, 200, 55, 350) / 150, tinta(345, 250, 355, 350) / 100};
        for (int i = 0; i < 4; i++) COMPROBAR(t[i] > .24 && t[i] < .55, "marco con %s, lado %d: %.3f", f[k], i, t[i]);
    }
    /* con las esquinas pisadas, un lado del otro sentido, transparencia o una raya baja: la ventana que no ve una pinta igual las demás */
    static const char *const juntas[] = {
        "50.3 20.7 300 279.6 re W n 300 200 m 310 210 l S 50.3 299.82 300 .48 re 349.82 20.7 .48 279.6 re f",
        "50.3 20.7 300 279.6 re W n 300 200 m 310 210 l S 50.3 299.82 300 .48 re 349.82 20.7 .48 279.6 re f*",
        "50.3 20.7 300 279.6 re W n 300 200 m 310 210 l S 50.3 299.82 300 .48 re 350.3 20.7 -.48 279.6 re f",
        "/G gs 50.3 20.7 300 279.6 re W n 300 200 m 310 210 l S 50.3 299.82 300 .48 re 349.82 20.7 .48 279.6 re f",
        "50.3 20.7 300 279.6 re W n 50.3 300.1 300 .2 re 50.3 20.7 20 100 re 300 20.7 20.3 100.4 re f*",
        "50.3 20.7 300 279.6 re W n 200 200 .5 .5 re f* 60 299.94 60 .48 re f* 220 299.94 100 .48 re f*", /* cada una, una vez */
        "50.3 20.7 300 279.6 re W n 60 300 .5 .5 re f* 220 200 100 150 re f*", /* el punto cierra el lote, también fuera de la ventana */
        "50.3 20.7 300 279.6 re W n 60 300 60 .48 re f 220 200 100 150 re f", /* la raya no lo cierra */
        /* de 1 de alto, que en una ventana puede medir algo menos */
        "44.186 197.597 248.34 265.089 re W n 1 1 0 rg 44.186 197.597 248.34 277.089 re f* 0 0 1 rg 32.485 197.298 245.619 1 re f",
        "44.186 197.597 248.34 265.089 re W n 1 1 0 rg 44.186 197.597 248.34 277.089 re f 0 0 1 rg 32.485 197.298 245.619 1 re f*"};
    for (int k = 0; k < 10; k++) {
        snprintf(que, sizeof(que), "juntas %d", k);
        dibuja(que, juntas[k]);
    }
    /* las que se pisan, con su regla: dos iguales se anulan con f* */
    dibuja("dos iguales", "50 20 300 280.3 re W n 300 200 m 310 210 l S 60 299.9 200 .4 re 60 299.9 200 .4 re f*");
    COMPROBAR(tinta(80, 95, 250, 105) == 0, "dos iguales: tinta");
    /* fuera del recorte no se pinta nada */
    dibuja("fuera", "50 20 300 280.3 re W n 300 200 m 310 210 l S 60 300.31 200 .4 re f 20 200 29.9 .4 re f");
    COMPROBAR(tinta(80, 90, 250, 105) == 0 && tinta(0, 150, 49, 250) == 0, "fuera: tinta");
    return resultado("raya_en_orilla");
}
