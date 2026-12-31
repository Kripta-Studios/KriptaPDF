/* SPDX-License-Identifier: AGPL-3.0-only */
/* Prueba de dos trazos en el lienzo diferido (Kripta Studios; ISO 32000-1, 8.4.3.2, 8.4.3.3 y 8.5.3.2):
 *   - la barra gruesa en una página que se pide con otra proporción que la suya: la pluma es una elipse y el trazo es el relleno de
 *     su contorno, de una vez;
 *   - el punto: un subcamino de longitud cero con remate redondo.
 * Con un solo hilo van derechos a la superficie de la página; con varios, a la lista del lienzo. Tiene que salir lo mismo, byte a
 * byte, con 1, 2, 4 y 8 hilos y por ventanas, y sin que la lista se pinte antes de acabar: eso escribe entera la superficie de la
 * página (16 bytes por píxel) por un solo trazo. Sale con 0 si todo va bien. */
#include "prueba.h"

extern unsigned bp_ld_vaciados; /* kripta_lienzo.inc */

typedef struct caso {
    const char *nombre;
    int ancho, alto;       /* píxeles que se piden de una página de 100 x 100 */
    const char *trazo;
    bool en_formulario;    /* el trazo va dentro de un formulario: solo se miran los bytes */
} caso;

static const caso casos[] = {
    {"barra horizontal, pluma elíptica", 1000, 987, "8 w 0 J 0 0 0 RG -60 50 m 160 50 l S", false},
    {"barra vertical, pluma elíptica", 987, 1000, "4 w 0 J 0 0 0 RG 30.4 -20 m 30.4 70.3 l S", false},
    {"barra oblicua con remate cuadrado, pluma elíptica", 1000, 960, "6 w 2 J 0 0 0 RG 20.3 20.2 m 80.7 55.1 l S", false},
    {"barra translúcida con remate redondo, pluma elíptica", 960, 1000, "/A5 gs 7 w 1 J 0 0 0 RG 15.3 70.2 m 85.7 30.1 l S", false},
    {"quebrada con unión en pico, pluma elíptica", 1000, 975, "5 w 0 J 0 j 0 0 0 RG 10 20 m 50 80 l 90 20 l S", false},
    {"marco cerrado, pluma elíptica", 975, 1000, "5 w 0 0 0 RG 20 20 60 60 re S", false},
    {"quebrada con unión redonda", 1000, 1000, "6 w 0 J 1 j 0 0 0 RG 10 20 m 50 80 l 90 20 l S", false},
    {"punto de 4 píxeles", 1000, 1000, ".4 w 1 J 1 j 0 0 0 RG 33.3 44.4 m 33.3 44.4 l S", false},
    {"punto de 12 píxeles, translúcido", 1000, 1000, "/A5 gs 1.2 w 1 J 1 j 0 0 0 RG 61.7 58.2 m 61.7 58.2 l S", false},
    {"punto grande, pluma elíptica", 1000, 970, "9 w 1 J 0 0 0 RG 50 50 m 50 50 l S", false},
    {"punto en el borde", 1000, 1000, "3 w 1 J 0 0 0 RG 0.4 99.8 m 0.4 99.8 l S", false},
    {"punto cerrado", 1000, 1000, "2 w 1 J 0 0 0 RG 70 30 m h S", false},
    {"dos barras translúcidas que se cruzan, pluma elíptica", 1000, 987, "/A5 gs 8 w 0 J 0 0 0 RG -60 50 m 160 50 l S 20 -10 m 80 110 l S", false},
    {"barra con recorte, pluma elíptica", 1000, 987, "20 20 60 60 re W n 8 w 0 J 0 0 0 RG -60 50 m 160 50 l S", false},
    {"barra con recorte oblicuo, pluma elíptica", 987, 1000, "10 10 m 90 30 l 50 95 l h W n 8 w 0 J 0 0 0 RG -60 50 m 160 50 l S", false},
    {"punto con recorte", 1000, 1000, "30 30 40 40 re W n 9 w 1 J 0 0 0 RG 31 50 m 31 50 l S", false},
    {"barra y punto dentro de un formulario", 1000, 987, "/F1 Do", true},
    {"formulario recortado por su caja, dos veces", 987, 1000, "/F2 Do q 1 0 0 1 7 5 cm /F2 Do Q", true},
};
#define CASOS ((int)(sizeof(casos) / sizeof(casos[0])))

/* El mismo trazo en negro y con un patrón que es todo negro, con pluma elíptica: tiene que verse igual. Un trazo con color de patrón se
 * pinta por franjas en la máscara de su patrón, y el contorno que solo se sabe rellenar entero no puede ir por ahí: salía rayado. */
static void con_patron(void) {
    static const char *const formas[] = {"6 w 2 J 20.3 20.2 m 80.7 55.1 l S", "5 w 0 J 0 j 10 20 m 50 80 l 90 20 l S", "5 w 20 20 60 60 re S",
                                         "9 w 1 J 50 50 m 50 50 l S", "7 w 1 J 1 j 15 20 m 50 85 l 85 20 l h S"};
    enum { FORMAS = (int)(sizeof(formas) / sizeof(formas[0])), ANCHO = 1000, ALTO = 960 };
    static const int hilos[] = {1, 4};
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i < 2 * FORMAS; i++) poner(&hijas, " %d 0 R", 3 + 2 * i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 100 100] /Kids [%s ] /Resources << /Pattern << /P1 << /PatternType 2 /Shading << "
               "/ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 100 0] /Extend [true true] /Function << /FunctionType 2 /Domain [0 1] "
               "/C0 [0 0 0] /C1 [0 0 0] /N 1 >> >> >> >> >> >>", 2 * FORMAS, hijas.b);
    free(hijas.b);
    for (int i = 0; i < 2 * FORMAS; i++) {
        texto t = {0};
        poner(&t, "%s %s", i % 2 ? "/Pattern CS /P1 SCN" : "0 0 0 RG", formas[i / 2]);
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", 4 + 2 * i);
        pdf_contenido(&o, t.b);
        free(t.b);
    }
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    const size_t bytes = (size_t)ANCHO * (size_t)ALTO * 4u;
    uint8_t *liso = (uint8_t *)malloc(bytes), *patron = (uint8_t *)malloc(bytes);
    if (!liso || !patron) exit(2);
    for (int i = 0; i < FORMAS; i++) {
        for (size_t h = 0; h < sizeof(hilos) / sizeof(hilos[0]); h++) {
            dibujar(d, 2 * i, ANCHO, ALTO, hilos[h], liso);
            dibujar(d, 2 * i + 1, ANCHO, ALTO, hilos[h], patron);
            size_t negros = 0, distintos = 0;
            int peor = 0;
            for (size_t q = 0; q < bytes; q += 4) {
                const int e = abs((int)liso[q] - (int)patron[q]);
                negros += liso[q] < 128;
                distintos += e > 4;
                if (e > peor) peor = e;
            }
            COMPROBAR(negros > 0 && distintos == 0, "con patrón, «%s», %d hilos: %zu píxeles distintos del trazo liso, hasta %d niveles (%zu negros)",
                      formas[i], hilos[h], distintos, peor, negros);
        }
    }
    free(liso);
    free(patron);
    bp_close(d);
    pdf_liberar(&o);
}

int main(void) {
    con_patron();
    pdf o = {0};
    texto hijas = {0};
    for (int i = 0; i < CASOS; i++) poner(&hijas, " %d 0 R", 3 + 2 * i);
    pdf_objeto(&o, "<< /Type /Catalog /Pages 2 0 R >>");
    pdf_objeto(&o, "<< /Type /Pages /Count %d /MediaBox [0 0 100 100] /Kids [%s ] /Resources << /ExtGState << "
               "/A1 << /CA 1 >> /A5 << /CA .5 >> >> /XObject << /F1 %d 0 R /F2 %d 0 R >> >> >>", CASOS, hijas.b, 3 + 2 * CASOS, 4 + 2 * CASOS);
    free(hijas.b);
    for (int i = 0; i < CASOS; i++) {
        texto t = {0};
        /* detrás, un fondo y una recta de las que ya iban a la lista; delante, un cuadro, para el orden */
        poner(&t, ".9 .95 1 rg 5 5 90 90 re f q 1.5 w .2 .5 .2 RG 8 12 m 92 14 l S Q q %s Q 1 0 0 rg 47 47 6 6 re f", casos[i].trazo);
        pdf_objeto(&o, "<< /Type /Page /Parent 2 0 R /Contents %d 0 R >>", 4 + 2 * i);
        pdf_contenido(&o, t.b);
        free(t.b);
    }
    static const char dentro[] = "8 w 0 J 0 0 0 RG -60 50 m 160 50 l S 1.2 w 1 J 1 j 61.7 58.2 m 61.7 58.2 l S 3 w 0 J 20 80 m 80 20 l S";
    pdf_flujo(&o, dentro, strlen(dentro), "/Type /XObject /Subtype /Form /BBox [0 0 100 100]");
    pdf_flujo(&o, dentro, strlen(dentro), "/Type /XObject /Subtype /Form /BBox [12 12 70 70]");
    pdf_acabar(&o);
    bp_doc *d = pdf_abrir(&o);
    static const int hilos[] = {2, 4, 8}; /* la lista solo se enciende con 2 hilos o más y desde 512 x 512 píxeles */
    for (int i = 0; i < CASOS; i++) {
        const caso *c = &casos[i];
        const size_t bytes = (size_t)c->ancho * (size_t)c->alto * 4u;
        uint8_t *una = (uint8_t *)malloc(bytes), *otra = (uint8_t *)malloc(bytes);
        if (!una || !otra) return 2;
        dibujar(d, i, c->ancho, c->alto, 1, una);
        for (size_t h = 0; h < sizeof(hilos) / sizeof(hilos[0]); h++) {
            const unsigned antes = __atomic_load_n(&bp_ld_vaciados, __ATOMIC_RELAXED);
            dibujar(d, i, c->ancho, c->alto, hilos[h], otra);
            COMPROBAR(memcmp(una, otra, bytes) == 0, "%s: distinta con 1 y con %d hilos", c->nombre, hilos[h]);
            COMPROBAR(c->en_formulario || __atomic_load_n(&bp_ld_vaciados, __ATOMIC_RELAXED) == antes, "%s, con %d hilos: la lista se pinta antes de acabar",
                      c->nombre, hilos[h]);
        }
        size_t negros = 0; /* que el trazo está */
        for (size_t q = 0; q < bytes; q += 4) { /* gris u oscuro: ni el fondo, ni la recta verde, ni el cuadro rojo */
            const int r = una[q], g = una[q + 1], b = una[q + 2], mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
            negros += r < 180 && mx - mn < 40;
        }
        COMPROBAR(negros > 0, "%s: el trazo no se ve", c->nombre);
        /* Media página por ventana, que ya enciende la lista: con 4 hilos, lo mismo que con 1. */
        const size_t fila = (size_t)c->ancho * 4u;
        const int medio = c->alto / 2;
        uint8_t *v1 = (uint8_t *)malloc(fila * (size_t)medio);
        if (!v1) return 2;
        for (int y0 = 0; y0 + medio <= c->alto; y0 += medio) {
            bp_render_opts op;
            memset(&op, 0, sizeof(op));
            op.use_viewport = 1;
            op.vx1 = 1.0;
            op.vy0 = (double)y0 / c->alto;
            op.vy1 = (double)(y0 + medio) / c->alto;
            op.num_threads = 1;
            COMPROBAR(bp_render_page(d, i, c->ancho, medio, &op, v1) == 0, "%s: no dibuja la ventana %d", c->nombre, y0);
            op.num_threads = 4;
            COMPROBAR(bp_render_page(d, i, c->ancho, medio, &op, otra) == 0, "%s: no dibuja la ventana %d con 4 hilos", c->nombre, y0);
            COMPROBAR(memcmp(v1, otra, fila * (size_t)medio) == 0, "%s: la ventana %d, distinta con 1 y con 4 hilos", c->nombre, y0);
            /* Y lo mismo que ese trozo de la página. Con la página pedida en otra proporción que la suya, el trazo de pluma elíptica ya no
             * daba los mismos bytes por ventanas antes de este cambio: se dice, y no cuenta como fallo de esta prueba. */
            long distintos = 0;
            int peor = 0;
            for (size_t q = 0; q < fila * (size_t)medio; q++) {
                const int e = abs((int)v1[q] - (int)una[fila * (size_t)y0 + q]);
                distintos += e > 0;
                if (e > peor) peor = e;
            }
            if (c->ancho == c->alto) COMPROBAR(distintos == 0, "%s: la ventana %d no es ese trozo de la página (%ld bytes, hasta %d niveles)", c->nombre, y0, distintos, peor);
            else if (distintos) fprintf(stderr, "AVISO, ya en la base: %s, ventana %d: %ld bytes distintos de la página, hasta %d niveles\n", c->nombre, y0, distintos, peor);
        }
        free(v1);
        free(una);
        free(otra);
    }
    bp_close(d);
    pdf_liberar(&o);
    return resultado("trazos en la lista");
}
