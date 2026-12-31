/* SPDX-License-Identifier: AGPL-3.0-only */
/* Lo que se cobra a una página por los formularios que heredan el color de quien los llama (kripta_herencia_cuenta.inc; Kripta Studios).
 * El tope cae en el mismo sitio aunque la caché de texturas sea pequeña, con cualquier número de hilos, al repetir la página, después de
 * otras del documento, y esté el mismo formulario suelto o dentro de otro. */
#include "prueba.h"
#include "bp_internal.h"

/* La página k de abrir con h hilos, en un documento nuevo. */
static void sola(pdf *p, size_t memoria, int k, int lado, int h, uint8_t *b) {
    bp_doc *d = pdf_abrir(p);
    if (memoria) d->mem_budget_bytes = memoria;
    dibujar(d, k, lado, lado, h, b);
    bp_close(d);
}

static int distintos(const uint8_t *a, const uint8_t *b, int lado) {
    int mal = 0;
    for (size_t i = 0; i < (size_t)lado * (size_t)lado * 4u; i += 4) mal += memcmp(a + i, b + i, 4) != 0;
    return mal;
}

/* Los que no heredan el rojo de la página salen negros. */
static int negros(const uint8_t *a, int lado) {
    int n = 0;
    for (size_t i = 0; i < (size_t)lado * (size_t)lado * 4u; i += 4) n += a[i] < 40 && a[i + 1] < 40 && a[i + 2] < 40;
    return n;
}

/* Las páginas de p, cada una como sale sola con un hilo: con más hilos, repetidas y después de las otras. Bit k de pasan: la página k
 * llega al tope, así que tiene algo negro; las otras, nada. */
static void siempre_igual(const char *caso, pdf *p, size_t memoria, int paginas, int lado, unsigned pasan) {
    enum { MAX = 4 };
    static const int hilos[] = {1, 8, 2, 4};
    uint8_t *bien[MAX], *b = (uint8_t *)malloc((size_t)lado * (size_t)lado * 4u);
    if (!b || paginas > MAX) exit(2);
    for (int k = 0; k < paginas; k++) {
        bien[k] = (uint8_t *)malloc((size_t)lado * (size_t)lado * 4u);
        if (!bien[k]) exit(2);
        sola(p, memoria, k, lado, 1, bien[k]);
        const int n = negros(bien[k], lado);
        COMPROBAR((n > 0) == ((pasan >> k & 1u) != 0), "%s, página %d: %d píxeles negros", caso, k + 1, n);
        for (int j = 1; j < 4; j++) {
            sola(p, memoria, k, lado, hilos[j], b);
            const int mal = distintos(bien[k], b, lado);
            COMPROBAR(mal == 0, "%s, página %d, documento nuevo con %d hilos: %d píxeles distintos", caso, k + 1, hilos[j], mal);
        }
    }
    for (int sentido = 0; sentido < 2; sentido++) {
        bp_doc *d = pdf_abrir(p);
        if (memoria) d->mem_budget_bytes = memoria;
        for (int j = 0; j < 2; j++) {
            for (int i = 0; i < paginas; i++) {
                const int k = sentido ? paginas - 1 - i : i;
                dibujar(d, k, lado, lado, hilos[j], b);
                const int mal = distintos(bien[k], b, lado);
                COMPROBAR(mal == 0, "%s, página %d, vuelta %d%s con %d hilos: %d píxeles distintos", caso, k + 1, j + 1,
                          sentido ? " al revés" : "", hilos[j], mal);
            }
        }
        bp_close(d);
    }
    for (int k = 0; k < paginas; k++) free(bien[k]);
    free(b);
}

/* Un formulario que pinta lo que dice dibujo y cuesta unos `coste` millones: cada byte cuenta 64, y los espacios se leen enseguida. */
static void formulario(pdf *p, const char *dibujo, int coste, const char *extra) {
    const size_t n = strlen(dibujo), total = n + (size_t)coste * 1000000u / 64u;
    char *b = (char *)malloc(total);
    if (!b) exit(2);
    memset(b, ' ', total);
    memcpy(b, dibujo, n);
    pdf_flujo(p, b, total, "/Type /XObject /Subtype /Form /BBox [0 0 400 400] %s", extra);
    free(b);
}

/* Doce texturas de 40 millones que no caben a la vez en una caché de 4 MB, usadas cinco veces cada una: rehacer la que se ha expulsado
 * no se paga otra vez. Con la lista de dibujo siguen en uso y no se expulsan, así que ahí no se rehace ninguna. */
static void cache_pequena(void) {
    enum { FORMAS_C = 12 };
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents 4 0 R /Resources 5 0 R >>");
    poner(&t, "1 0 0 rg\n");
    for (int i = 0; i < 5 * FORMAS_C; i++) poner(&t, "q 1 0 0 1 %d %d cm /F%d Do Q\n", i % 23, i % 31, i % FORMAS_C);
    pdf_contenido(&p, t.b);
    free(t.b);
    t = (texto){0};
    poner(&t, "<< /XObject <<");
    for (int i = 0; i < FORMAS_C; i++) poner(&t, " /F%d %d 0 R", i, 6 + i);
    poner(&t, " >> >>");
    pdf_objeto(&p, "%s", t.b);
    free(t.b);
    for (int i = 0; i < FORMAS_C; i++) {
        t = (texto){0};
        poner(&t, "%d %d 80 24 re f ", i * 70 % 320, i * 130 % 360);
        formulario(&p, t.b, 40, "");
        free(t.b);
    }
    pdf_acabar(&p);
    siempre_igual("caché pequeña", &p, (size_t)150 << 20, 1, 400, 0); /* 4 MB para las texturas */
    siempre_igual("caché normal", &p, 0, 1, 400, 0);
    pdf_liberar(&p);
}

/* X suelto y dentro de Y y de Z, en varios órdenes: cada uno se paga una vez en la página, lo use quien lo use. X, Y y Z juntos no llegan
 * al tope, aunque pagando X dos veces sí; con W se pasa. La primera vez que sale uno no se cobra: van tres veces cada uno. */
static void suelto_y_dentro(void) {
    enum { HOJAS = 4 };
    static const char *const orden[HOJAS] = {"XYZXYZXYZ", "ZYXZYXZYX", "YZXYZXYZX", "WYXZWYXZWYXZ"};
    pdf p = {0};
    pdf_arbol(&p, HOJAS, 3, 2);
    for (int k = 0; k < HOJAS; k++) {
        texto t = {0};
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] /Contents %d 0 R /Resources %d 0 R >>", 4 + 2 * k, 3 + 2 * HOJAS);
        poner(&t, "1 0 0 rg\n");
        for (int i = 0; orden[k][i]; i++) poner(&t, "q 1 0 0 1 %d %d cm /%c Do Q\n", i, 28 * i, orden[k][i]);
        pdf_contenido(&p, t.b);
        free(t.b);
    }
    char recursos[40];
    snprintf(recursos, sizeof(recursos), "/Resources %d 0 R", 3 + 2 * HOJAS);
    pdf_objeto(&p, "<< /XObject << /X %d 0 R /Y %d 0 R /Z %d 0 R /W %d 0 R >> >>", 4 + 2 * HOJAS, 5 + 2 * HOJAS, 6 + 2 * HOJAS, 7 + 2 * HOJAS);
    formulario(&p, "10 10 30 30 re f ", 450, "");
    formulario(&p, "60 10 30 30 re f q 1 0 0 1 90 0 cm /X Do Q ", 100, recursos);
    formulario(&p, "60 50 30 30 re f q 1 0 0 1 90 40 cm /X Do Q ", 100, recursos);
    formulario(&p, "200 10 30 30 re f ", 400, "");
    pdf_acabar(&p);
    siempre_igual("suelto y dentro", &p, 0, HOJAS, 400, 8u);
    siempre_igual("suelto y dentro, caché pequeña", &p, (size_t)150 << 20, HOJAS, 400, 8u);
    pdf_liberar(&p);
}

/* Página de 200 x 200 con n copias de un formulario, cada una de un color; son un grupo que pinta dos veces otro que hereda el suyo, o, con
 * escrito, uno por copia con el color dentro, que no gasta de los topes. */
static pdf copias(int n, bool escrito) {
#define COLOR(i) (i) * 37 % 101 / 100.0, (i) * 53 % 101 / 100.0, 1.0 - (i) / 101 / 50.0 /* todos distintos */
#define TRIANGULO "-60 -40 m 80 -45 l 10 75 l h f"
#define CON_GRUPO "/Type /XObject /Subtype /Form /BBox [-110 -110 110 110] /Group << /S /Transparency /CS /DeviceRGB /I true >> "
    pdf p = {0};
    texto x = {0}, c = {0};
    pdf_arbol(&p, 1, 3, 1);
    for (int i = 0; i < n; i++) {
        poner(&c, "q .9 .1 -.1 .9 %d %d cm %.2f %.2f %.2f rg /F%d Do Q\n", 80 + i * 7 % 41, 80 + i * 11 % 41, COLOR(i), escrito ? i : 0);
        if (escrito || i == 0) poner(&x, "/F%d %d 0 R ", i, 5 + i);
    }
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R /Resources << /XObject << %s >> >> >>", x.b);
    pdf_contenido(&p, c.b);
    free(x.b);
    free(c.b);
    for (int i = 0; escrito && i < n; i++) {
        x = (texto){0};
        poner(&x, "%.2f %.2f %.2f rg q .8 0 0 .8 0 0 cm " TRIANGULO " 1 0 0 1 18 -10 cm " TRIANGULO " Q", COLOR(i));
        pdf_flujo(&p, x.b, x.n, CON_GRUPO "/Resources << >>");
        free(x.b);
    }
    if (!escrito) {
        static const char dos[] = "q .8 0 0 .8 0 0 cm /H Do 1 0 0 1 18 -10 cm /H Do Q";
        pdf_flujo(&p, dos, strlen(dos), CON_GRUPO "/Resources << /XObject << /H 6 0 R >> >>");
        pdf_flujo(&p, TRIANGULO, strlen(TRIANGULO), "/Type /XObject /Subtype /Form /BBox [-110 -110 110 110] /Resources << >>");
    }
    pdf_acabar(&p);
    return p;
}

/* El tope de los píxeles se cuenta en páginas: 160 copias de colores distintos salen con el suyo a cualquier tamaño, y no solo a los pequeños. */
static void colores_a_todos_los_tamanos(void) {
    static const int lados[] = {250, 500, 1100};
    pdf p = copias(160, false), q = copias(160, true);
    for (int k = 0; k < 3; k++) {
        const int lado = lados[k];
        uint8_t *a = (uint8_t *)malloc((size_t)lado * (size_t)lado * 4u), *b = (uint8_t *)malloc((size_t)lado * (size_t)lado * 4u);
        if (!a || !b) exit(2);
        sola(&p, 0, 0, lado, 1, a);
        sola(&q, 0, 0, lado, 1, b);
        int mal = 0;
        for (size_t i = 0; i < (size_t)lado * (size_t)lado * 4u; i++) mal += abs((int)a[i] - (int)b[i]) > 24;
        COMPROBAR(mal * 50 < lado * lado, "160 colores a %d: %d valores de otro color", lado, mal);
        free(a);
        free(b);
    }
    siempre_igual("160 colores", &p, 0, 1, 400, 0);
    siempre_igual("160 colores, caché pequeña", &p, (size_t)150 << 20, 1, 400, 0);
    pdf_liberar(&p);
    pdf_liberar(&q);
}

/* Con muchas más copias se llega al tope de los píxeles, y cae en la misma. */
static void tope_de_pixeles(void) {
    enum { COPIAS = 1200 };
    pdf p = copias(COPIAS, false);
    siempre_igual("tope de píxeles", &p, 0, 1, 200, 1u);
    siempre_igual("tope de píxeles, caché pequeña", &p, (size_t)150 << 20, 1, 200, 1u);
    pdf_liberar(&p);
}

/* Formularios que se llaman unos a otros, cuatro capas con tres llamadas cada uno: con un color distinto en cada llamada de la página, las
 * texturas no caben en la caché y rehacer una es rehacer las que lleva dentro. Se llega al tope antes que con copias sueltas, que con esos
 * píxeles no llegarían, y cae siempre en la misma. */
static void unos_dentro_de_otros(void) {
    enum { ANCHO = 24, CAPAS = 4, LLAMADAS = 80 };
    pdf p = {0};
    texto t = {0};
    pdf_arbol(&p, 1, 3, 1);
    pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R /Resources 5 0 R >>");
    for (int i = 0; i < LLAMADAS; i++) poner(&t, "%.2f %.2f %.2f rg /F%d Do\n", COLOR(i), (CAPAS - 1) * ANCHO + i % ANCHO);
    pdf_contenido(&p, t.b);
    free(t.b);
    t = (texto){0};
    poner(&t, "<< /XObject <<");
    for (int i = 0; i < CAPAS * ANCHO; i++) poner(&t, " /F%d %d 0 R", i, 6 + i);
    poner(&t, " >> >>");
    pdf_objeto(&p, "%s", t.b);
    free(t.b);
    for (int i = 0; i < CAPAS * ANCHO; i++) {
        t = (texto){0};
        poner(&t, "%d %d 9 9 re f", i * 37 % 190, i * 71 % 190);
        for (int k = 0; i >= ANCHO && k < 3; k++) poner(&t, " /F%d Do", (i / ANCHO - 1) * ANCHO + (i * 7 + k * 5) % ANCHO);
        pdf_flujo(&p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Resources 5 0 R");
        free(t.b);
    }
    pdf_acabar(&p);
    siempre_igual("unos dentro de otros", &p, 0, 1, 200, 1u);
    siempre_igual("unos dentro de otros, caché pequeña", &p, (size_t)150 << 20, 1, 200, 1u);
    pdf_liberar(&p);
}

/* La ventana de una página gasta del tope de la página entera: sus cuatro cuartos salen como ella, sin llegar al tope y pasándolo. */
static void ventanas(int n, int lado) {
    const int medio = lado / 2;
    static uint8_t todo[600 * 600 * 4], trozo[300 * 300 * 4];
    if (lado > 600) exit(2);
    pdf p = copias(n, false);
    sola(&p, 0, 0, lado, 1, todo);
    for (int k = 0; k < 4; k++) {
        const int x0 = k % 2 * medio, y0 = k / 2 * medio;
        bp_render_opts o = {.num_threads = 1 + k, .use_viewport = 1, .vx0 = x0 / (double)lado, .vx1 = (x0 + medio) / (double)lado,
                            .vy0 = y0 / (double)lado, .vy1 = (y0 + medio) / (double)lado};
        bp_doc *d = pdf_abrir(&p);
        COMPROBAR(bp_render_page(d, 0, medio, medio, &o, trozo) == 0, "no dibuja la ventana %d", k + 1);
        bp_close(d);
        int mal = 0;
        for (int y = 0; y < medio; y++)
            for (int i = 0; i < medio * 4; i++) mal += abs((int)trozo[y * medio * 4 + i] - (int)todo[((y0 + y) * lado + x0) * 4 + i]) > 24;
        COMPROBAR(mal * 50 < medio * medio, "%d copias, ventana %d: %d valores de otro color", n, k + 1, mal);
    }
    pdf_liberar(&p);
}

int main(void) {
    cache_pequena();
    suelto_y_dentro();
    colores_a_todos_los_tamanos();
    tope_de_pixeles();
    unos_dentro_de_otros();
    ventanas(160, 600);
    ventanas(1100, 200);
    return resultado("cuenta_heredada");
}
