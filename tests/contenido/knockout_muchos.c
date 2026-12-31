/* SPDX-License-Identifier: AGPL-3.0-only */
/* Grupos knockout con muchos objetos (Kripta Studios; bp_ko_coste, ISO 32000-1, 11.4.6): cada objeto quita lo que tapa de los anteriores, sean
 * dos o doscientos. Donde el último lo cubre todo, el grupo es el último solo. Y de cada uno se compone solo su caja, que tiene que coger todo lo
 * que pinta: repetido en el mismo sitio, en los píxeles de dentro es como pintarlo una vez. */
#include "prueba.h"

enum { LADO = 200, PX = 600 };
static uint8_t todos[PX * PX * 4], ultimo[PX * PX * 4], otra[PX * PX * 4];

/* Los objetos de n - 1 a 0 (o solo el 0, que es el último, y sin knockout) de la clase c, en un grupo con estos /I y estado. */
static bp_doc *hacer(pdf *p, int c, int n, bool solo, const char *grupo, const char *gs) {
    texto t = {0};
    pdf_arbol(p, 1, 3, 1);
    pdf_objeto(p, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R /Resources << /XObject << /G 5 0 R >> >> >>", LADO, LADO);
    pdf_contenido(p, ".9 .8 .3 rg 0 0 200 200 re f /G Do");
    poner(&t, "/X gs ");
    for (int i = solo ? 0 : n - 1; i >= 0; i--) {
        const int r = i * 7 % 10, g = i * 3 % 10, b = (i + 4) % 10;
        poner(&t, ".%d .%d .%d rg .%d .%d .%d RG ", r, g, b, g, b, r);
        if (c == 0) poner(&t, "0 0 200 200 re f\n");                                               /* la página entera */
        else if (c == 1) poner(&t, "%d %d m 190 100 l 100 %d l h f\n", 10 + i % 7, 10, 190);      /* se pisan casi todo; bordes inclinados */
        else if (c == 2) poner(&t, "40 w 20 100 m 180 100 l S\n");                                 /* un trazo */
        else if (c == 3) poner(&t, "20 w 40 40 120 120 re B\n");                                   /* relleno y trazo */
        else if (c == 4) poner(&t, "BT /T 90 Tf 30 60 Td (Kri) Tj ET\n");                         /* texto */
        else if (c == 5) poner(&t, "9 w 0 j 40 M BT /T 80 Tf 1 Tr .8 .5 -.4 .9 60 40 Tm [(AM) 200 (v)] TJ ET\n"); /* el borde de unas letras giradas */
        else if (c == 6) poner(&t, "q 0 80 -70 0 160 40 cm /I Do Q\n");                           /* una imagen de lado, que es una máscara */
        else poner(&t, "q 0 1 -1 0 150 30 cm /F Do Q\n");                                           /* un formulario de lado */
    }
    pdf_flujo(p, t.b, t.n, "/Type /XObject /Subtype /Form /BBox [0 0 200 200] /Group << /S /Transparency /K %s %s >> /Resources << "
              "/ExtGState << /X << %s >> >> /Font << /T 6 0 R >> /XObject << /I 7 0 R /F 8 0 R >> >>", solo ? "false" : "true", grupo, gs);
    free(t.b);
    pdf_objeto(p, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >>");
    pdf_flujo(p, "\x7e", 1, "/Type /XObject /Subtype /Image /Width 1 /Height 1 /BitsPerComponent 1 /ImageMask true");
    pdf_flujo(p, "0 0 90 60 re f 10 60 20 40 re f", 31, "/Type /XObject /Subtype /Form /BBox [0 0 90 100] /Resources << >>");
    pdf_acabar(p);
    return pdf_abrir(p);
}

static int peor(const uint8_t *a, const uint8_t *b) {
    int m = 0;
    for (int i = 0; i < PX * PX * 4; i++) m = abs(a[i] - b[i]) > m ? abs(a[i] - b[i]) : m;
    return m;
}

int main(void) {
    static const char *const clase[] = {"página entera", "triángulos", "trazos", "relleno y trazo", "texto", "borde de letras", "imagen", "formulario"};
    static const int deja[] = {0, 0, 1600, 1600, 4000, 5000, 0, 400}; /* píxeles de borde */
    static const char *const estado[][3] = {{"aislado", "/I true", "/ca .5 /CA .5"}, {"no aislado", "/I false", "/ca .4 /CA .4 /BM /Multiply"}};
    for (int e = 0; e < 2; e++) {
        for (int c = 0; c < 8; c++) {
            if (c == 1) continue;
            for (int n = 25; n <= 200; n *= 8) {
                pdf p = {0}, q = {0};
                bp_doc *d = hacer(&p, c, n, false, estado[e][1], estado[e][2]), *u = hacer(&q, c, n, true, estado[e][1], estado[e][2]);
                dibujar(d, 0, PX, PX, 1, todos);
                dibujar(u, 0, PX, PX, 1, ultimo);
                /* los bordes de todos caen en los mismos píxeles: ahí se quedan algo de los de debajo, como dice la norma */
                int mal = 0;
                for (int i = 0; i < PX * PX; i++) {
                    int m = 0;
                    for (int k = 0; k < 3; k++) m = abs(todos[4 * i + k] - ultimo[4 * i + k]) > m ? abs(todos[4 * i + k] - ultimo[4 * i + k]) : m;
                    mal += m > 2;
                }
                COMPROBAR(mal <= deja[c], "%s, %s, %d objetos: %d píxeles no son los del último", clase[c], estado[e][0], n, mal);
                bp_close(d);
                bp_close(u);
                pdf_liberar(&p);
                pdf_liberar(&q);
            }
        }
    }
    for (int c = 0; c < 8; c++) { /* con cualquier número de hilos y por ventanas */
        pdf p = {0};
        bp_doc *d = hacer(&p, c, 40, false, "/I true", "/ca .5 /CA .5");
        dibujar(d, 0, PX, PX, 1, todos);
        for (int hilos = 2; hilos <= 8; hilos *= 2) {
            dibujar(d, 0, PX, PX, hilos, otra);
            COMPROBAR(peor(todos, otra) == 0, "%s: cambia hasta %d niveles con %d hilos", clase[c], peor(todos, otra), hilos);
        }
        for (int k = 0; k < 4; k++) {
            bp_render_opts o = {.num_threads = 1, .use_viewport = 1, .vx1 = 1.0, .vy0 = k / 4.0, .vy1 = (k + 1) / 4.0};
            COMPROBAR(bp_render_page(d, 0, PX, PX / 4, &o, otra) == 0, "no dibuja la ventana %d", k);
            int m = 0;
            for (int i = 0; i < PX * (PX / 4) * 4; i++) m = abs(otra[i] - todos[PX * (PX / 4) * 4 * k + i]) > m ? abs(otra[i] - todos[PX * (PX / 4) * 4 * k + i]) : m;
            COMPROBAR(m <= 1, "%s: la ventana %d, a %d niveles de la página", clase[c], k, m);
        }
        bp_close(d);
        pdf_liberar(&p);
    }
    return resultado("knockout_muchos");
}
