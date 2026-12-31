/* SPDX-License-Identifier: AGPL-3.0-only */
/* El mismo recorte dos veces, con una caja que se sale mucho de la página (Kripta Studios; bp_caja_huella, src/contenido/bp_render.c). Desde esa caja,
 * las que siguen van sin redondear a dieciseisavos de píxel: el segundo recorte tiene otros vértices, pero es el mismo, y lo que se pinta en
 * él tapa lo de antes. Una ventana que no ve esa caja tiene que reconocerlo igual. La caja va la primera, en medio, la última o fuera del
 * recorte; las cajas, con `re` de los dos signos, con m y l, giradas un cuarto de vuelta, con alguna sin anchura, con los
 * lados justo entre dos dieciseisavos y con el segundo recorte corrido menos de uno. */
#include "prueba.h"

enum { LADO = 400, PARTES = 4, VENTANA = LADO / PARTES, SITIOS = 5, MANERAS = 9, PAGINAS = SITIOS * MANERAS, CAJAS = 9, SUELTOS = 4 };
typedef enum { PRIMERA, MEDIO, ULTIMA, SUELTA, NINGUNA } sitio;

static void caja(texto *t, int manera, double x, double y, double w, double h) {
    if (manera == 1) poner(t, "%.7f %.7f %.7f %.7f re ", x + w, y, -w, h);
    else if (manera == 2) poner(t, "%.7f %.7f m %.7f %.7f l %.7f %.7f l %.7f %.7f l h ", x, y, x + w, y, x + w, y + h, x, y + h);
    else poner(t, "%.7f %.7f %.7f %.7f re ", x, y, w, h);
}

static void recorte(texto *t, int manera, sitio s, double largo, double corre) {
    const double punta = manera == 6 ? 1e-6 : manera == 7 ? -1e-6 : 0.0;
    poner(t, "q ");
    for (int i = 0; i < CAJAS; i++) {
        if ((s == PRIMERA && i == 0) || (s == MEDIO && i == CAJAS / 2)) caja(t, manera, 39.0 - largo, 38.66697, largo, 0.3);
        if (manera == 4 && i == 3) poner(t, "60 50 0 40 re ");
        if (manera >= 5 && manera <= 7) { /* a dos píxeles por unidad, lados justo entre dos dieciseisavos, o casi */
            const double x = 11.0 + 17.0 * i + (2 * (i % 8) + 1) / 64.0 + punta, y = 23.0 + 13.0 * i + (2 * (i % 5) + 1) / 64.0 + punta;
            caja(t, manera, x, y, i % 2 ? 0.21875 : 27.21875, i % 2 ? 31.3125 : 0.21875);
            continue;
        }
        caja(t, manera, 11.23110 + 17.3713 * i + corre, 23.37491 + 13.0371 * i + corre, i % 2 ? 0.21716 : 27.19716, i % 2 ? 31.3 : 0.20000 + 0.031 * i);
    }
    if (s == ULTIMA) caja(t, manera, 39.0 - largo, 38.66697, largo, 0.3);
    poner(t, "W n ");
}

/* La página, con esa caja larga o no: corta se sale un poco por la izquierda, y no cambia el redondeo de nada. */
static void escribir(texto *t, int manera, sitio s, bool larga) {
    const double largo = larga ? 136.95018 : 45.0;
    poner(t, "1 g 0 0 200 200 re f %s", manera == 3 ? "0 1 -1 0 200 0 cm " : "");
    recorte(t, manera, s, largo, 0.0);
    poner(t, "1 0 0 rg 0 0 200 200 re f Q ");
    if (s == SUELTA) poner(t, "0 .6 0 rg %.7f 180 %.7f 0.3 re f ", 39.0 - largo, largo);
    recorte(t, manera, s, largo, manera == 8 ? 0.011 : 0.0); /* el segundo, corrido menos de un dieciseisavo de píxel */
    poner(t, "0 0 1 rg 0 0 200 200 re f Q ");
}

static int distancia(const uint8_t *a, const uint8_t *b) {
    int z = 0;
    for (int c = 0; c < 4; c++) z = abs(a[c] - b[c]) > z ? abs(a[c] - b[c]) : z;
    return z;
}

int main(void) {
    pdf p = {0};
    pdf_arbol(&p, 2 * PAGINAS, 3, 2);
    for (int i = 0; i < 2 * PAGINAS; i++) {
        texto t = {0};
        escribir(&t, i / 2 % MANERAS, (sitio)(i / 2 / MANERAS), i % 2 == 0);
        pdf_objeto(&p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents %d 0 R /Resources << >> >>", 4 + 2 * i);
        pdf_flujo(&p, t.b, t.n, "%s", "");
        free(t.b);
    }
    pdf_acabar(&p);
    static uint8_t entera[LADO * LADO * 4], corta[LADO * LADO * 4], una[VENTANA * VENTANA * 4];
    bp_doc *d = pdf_abrir(&p);
    int mal = 0;
    for (int i = 0; i < PAGINAS; i++) {
        dibujar(d, 2 * i, LADO, LADO, 1, entera);
        dibujar(d, 2 * i + 1, LADO, LADO, 1, corta);
        int rojos = 0, distintos = 0, mayor = 0;
        for (int k = 0; k < LADO * LADO; k++) { /* el rojo de debajo asoma si el segundo no se reconoce */
            const uint8_t *a = entera + 4 * k, *b = corta + 4 * k;
            rojos += (a[0] > a[1] + 24 && !(b[0] > b[1] + 24)) || (a[2] > a[1] + 24 && a[0] > a[1] + 24 && !(b[0] > b[1] + 24));
        }
        for (int v = 0; v < PARTES * PARTES; v++) {
            const int vx = v % PARTES * VENTANA, vy = v / PARTES * VENTANA;
            bp_render_opts o;
            memset(&o, 0, sizeof(o));
            o.num_threads = v % 2 ? 8 : 1;
            o.use_viewport = 1;
            o.vx0 = (double)vx / LADO;
            o.vx1 = (double)(vx + VENTANA) / LADO;
            o.vy0 = (double)vy / LADO;
            o.vy1 = (double)(vy + VENTANA) / LADO;
            COMPROBAR(bp_render_page(d, 2 * i, VENTANA, VENTANA, &o, una) == 0, "página %d: no dibuja la ventana %d", i + 1, v);
            for (int y = 0; y < VENTANA; y++) {
                for (int x = 0; x < VENTANA; x++) {
                    const int z = distancia(entera + ((size_t)(vy + y) * LADO + (size_t)(vx + x)) * 4, una + (size_t)(y * VENTANA + x) * 4);
                    distintos += z > 1;
                    mayor = z > mayor ? z : mayor;
                }
            }
        }
        mal += distintos > SUELTOS || rojos > SUELTOS;
        COMPROBAR(distintos <= SUELTOS, "sitio %d, manera %d: %d píxeles distintos por ventanas, hasta %d niveles", i / MANERAS, i % MANERAS, distintos, mayor);
        COMPROBAR(rojos <= SUELTOS, "sitio %d, manera %d: asoma el primero en %d píxeles", i / MANERAS, i % MANERAS, rojos);
    }
    printf("%d páginas, %d mal\n", PAGINAS, mal);
    bp_close(d);
    pdf_liberar(&p);
    return resultado("recorte_lejos");
}
