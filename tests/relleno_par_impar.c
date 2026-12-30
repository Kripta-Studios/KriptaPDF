/* SPDX-License-Identifier: AGPL-3.0-only */
/* Rectángulos rellenos con la regla par-impar (Kripta Studios; bp_rellenar_par_impar). f* mira qué trozos quedan dentro (ISO 32000-1,
 * 8.5.3.3.3): en cajas que no se pisan son los de f, y tienen que salir los mismos bytes, también en una raya más baja que un cuarto de
 * píxel, que con f* desaparecía según dónde cayera. En las que se pisan, los que tapa un número impar de ellas. Igual con cualquier número
 * de hilos y por ventanas. */
#include "prueba.h"

enum { LADO = 400 };
static uint8_t una[LADO * LADO * 4], otra[LADO * LADO * 4];

static void dibuja(const char *que, const char *contenido, uint8_t *px) {
    pdf p = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << >> >>", LADO, LADO);
    pdf_contenido(&p, contenido);
    pdf_acabar(&p);
    bp_doc *d = pdf_abrir(&p);
    dibujar_igual(d, 0, LADO, px);
    for (int hilos = 2; hilos <= 8; hilos *= 2) {
        static uint8_t mas[sizeof(una)];
        dibujar(d, 0, LADO, LADO, hilos, mas);
        COMPROBAR(memcmp(px, mas, sizeof(mas)) == 0, "%s: distinta con %d hilos", que, hilos);
    }
    comprobar_ventanas(d, 0, LADO, 37);
    bp_close(d);
    pdf_liberar(&p);
}

static long tinta(const uint8_t *px) {
    long s = 0;
    for (int i = 0; i < LADO * LADO; i++) s += 255 - px[4 * i];
    return s;
}

/* a y b tienen que dar los mismos bytes, y algo de tinta si pinta. */
static void iguales(const char *que, const char *a, const char *b, bool pinta) {
    dibuja(que, a, una);
    dibuja(que, b, otra);
    long malos = 0;
    int peor = 0;
    for (int i = 0; i < LADO * LADO * 4; i++) {
        const int z = abs(una[i] - otra[i]);
        malos += z != 0;
        if (z > peor) peor = z;
    }
    COMPROBAR(malos == 0, "%s: %ld valores distintos, el que más, %d", que, malos, peor);
    COMPROBAR((tinta(otra) > 0) == pinta, "%s: tinta %ld", que, tinta(otra));
}

int main(void) {
    /* rayas de 0,06 a 0,18 px, cada una en otra altura del píxel; sueltas, como las escriben casi todos, y todas en un trayecto */
    static const char *const antes[] = {"", "1 0 0 -1 0 400 cm ", "0 380 380 -360 re W n "};
    for (int k = 0; k < 6; k++) {
        texto t[2] = {{0}, {0}};
        for (int r = 0; r < 2; r++) {
            const char *f = r ? "f*" : "f";
            poner(&t[r], "%s", antes[k / 2]);
            for (int i = 0; i < 38; i++) {
                const double y = 10 + 10.027 * i, alto = .06 + .0032 * i;
                if (i % 3 == 2) poner(&t[r], "20 %.3f m 350 %.3f l 350 %.3f l 20 %.3f l h ", y, y, y + alto, y + alto);
                else poner(&t[r], "20 %.3f 330 %.3f re ", y, alto);
                if (k % 2 == 0) poner(&t[r], "%s ", f);
            }
            if (k % 2) poner(&t[r], "%s", f);
        }
        char que[64];
        snprintf(que, sizeof que, "rayas, %s, con «%s»", k % 2 ? "juntas" : "sueltas", antes[k / 2]);
        iguales(que, t[0].b, t[1].b, true);
        free(t[0].b);
        free(t[1].b);
    }
    /* la que falta en un documento de verdad: 0,24 px, y ninguna de sus posiciones puede dejarla sin tinta */
    for (int i = 0; i < 38; i++) {
        char c[96];
        snprintf(c, sizeof c, "50 %.3f 300 .24 re f*", 200.0 + .02 * i);
        dibuja("raya suelta", c, una);
        const long s = tinta(una);
        COMPROBAR(s > 300 * 255 * .17 && s < 300 * 255 * .32, "raya en %.3f: tinta %ld", 200.0 + .02 * i, s);
    }
    /* cajas que se pisan: lo que tapan dos no se pinta; el sentido no cuenta, y dos iguales se anulan */
    iguales("cruz", "50 200.3 100.4 .2 re 150.6 200.3 199.4 .2 re 150.4 50 .2 150.3 re 150.4 200.5 .2 149.5 re f",
            "50 200.3 300 .2 re 150.4 50 .2 300 re f*", true);
    iguales("marco", "50 50 300 10 re 50 340 300 10 re 50 60 10 280 re 340 60 10 280 re 10 20.1 300 .2 re f", "50 50 300 300 re 60 60 280 280 re 10 20.1 300 .2 re f*", true);
    iguales("marco, al revés", "50 50 300 10 re 50 340 300 10 re 50 60 10 280 re 340 60 10 280 re 10 20.1 300 .2 re f", "50 50 300 300 re 60 340 280 -280 re 10 20.1 300 .2 re f*", true);
    iguales("dos iguales", "0 0 0 0 re n", "50 50.1 300 .2 re 50 50.1 300 .2 re f*", false);
    iguales("tres iguales", "50 50.1 300 .2 re f", "50 50.1 300 .2 re 50 50.1 300 .2 re 50 50.3 300 -.2 re f*", true);
    /* una ventana decide como la página: con muchas cajas, que en ella son menos, y con rayas fuera de la página que una pluma ancha no
     * deja descartar antes */
    static const int rejas[][2] = {{20, 979}, {20, 980}, {20, 981}, {500, 500}, {700, 1500}};
    for (size_t k = 0; k < sizeof rejas / sizeof *rejas; k++) {
        texto t = {0};
        for (int i = 0; i < rejas[k][0]; i++) poner(&t, "%.3f 5.1 .15 389.7 re ", 5 + 390.0 * i / rejas[k][0]);
        for (int i = 0; i < rejas[k][1]; i++) poner(&t, "5.1 %.3f 389.7 .1 re ", 5 + 390.0 * i / rejas[k][1]);
        poner(&t, "f*");
        char que[48];
        snprintf(que, sizeof que, "reja de %d x %d", rejas[k][0], rejas[k][1]);
        dibuja(que, t.b, una);
        free(t.b);
    }
    for (int y = -210; y <= 610; y += 10) {
        char c[128];
        snprintf(c, sizeof c, "100 w 30 40.1 340 .4 re 50 %d.3 300 .1 re f*", y);
        dibuja("raya fuera, con pluma ancha", c, una);
    }
    return resultado("relleno_par_impar");
}
