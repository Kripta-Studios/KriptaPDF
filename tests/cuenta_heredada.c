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

int main(void) {
    cache_pequena();
    suelto_y_dentro();
    return resultado("cuenta_heredada");
}
